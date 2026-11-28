#pragma once

/// @file ring.hpp
/// @brief A single-producer/single-consumer byte ring over caller memory.
///
/// A `RingBuffer` is one write index, one read index and a caller-owned `Span<u8>`: it never
/// allocates, locks or blocks, `push` accepts what fits and `pop` reads what is there, both
/// returning the byte count moved. `writable_span`/`commit` and `readable_span`/`release` lend a
/// contiguous run — the zero-copy path into the ring's own storage.
///
/// **Capacity.** The size is a runtime value, so the power-of-two requirement is a trapping
/// constructor rather than a `static_assert` that would force the capacity into the type; indices
/// are masked with `capacity - 1`, being monotonic and only ever subtracted.
///
/// **Threading: one producer, one consumer.** One thread may call `push`/`writable_span`/`commit`
/// and one, possibly different, thread `pop`/`readable_span`/`release` — or one thread for both
/// roles. Written bytes are published with a `Release` store to the write index and observed with
/// an `Acquire` load of it; freed space, the same way through the read index.
///
/// Each thread reads its own index `Relaxed`, since no other thread writes it; `x86-64` needs no
/// barrier for these pairs, and the ordering is written for the model, not for one architecture.
///
/// **Indices wrap** at `2^64` bytes. Not corruption: both wrap together and every use is a
/// difference or a mask, unless the consumer is a full `2^64` bytes behind, where `saturating_sub`
/// reports empty and the ring stalls, not misreports. That needs `2^64` bytes in flight through a
/// ring with a much smaller capacity; stated because it is not caught, not because it is reachable.
///
/// **Panic and IRQ.** Nothing allocates or locks, so any operation may run in IRQ context while the
/// one-producer rule holds. The copy loop is what that rests on, and nothing gates it: a plain byte
/// loop, and a `memcpy` from it would show only in an instantiated TU, which `check-freestanding`
/// never sees. Interrupts are not masked: an interrupted producer is two producers.
///
/// @unc Two producers or two consumers: there is no compare
/// exchange and no ownership token, so the race is undefined behaviour the type
/// does not detect. A `commit(n)` that exceeds the run `writable_span` returned
/// but still fits the free space: `commit` only traps when `n` would push the
/// used count past capacity. Resetting or reusing the ring while a peer still
/// holds a borrowed span, and a buffer that does not outlive the ring. The
/// power-of-two check is made once, at construction.

#include <dreadstd/core/align.hpp>
#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/sync/atomic.hpp>

namespace dreadstd::core
{
using dreadstd::sync::Atomic;
using dreadstd::sync::Order;
namespace detail
{
/// @param a the minuend
/// @param b the subtrahend
/// @return `a - b`, or `0` when `b > a`
/// @note The clamp absorbs a stale index load: a snapshot where the read index
/// appears ahead of the write index reports empty rather than wrapping around to
/// a huge count. It cannot occur with the producer and consumer rules obeyed.
[[nodiscard]] constexpr auto saturating_sub(usize a, usize b) noexcept -> usize
{
    return a > b ? a - b : 0;
}
}  // namespace detail

/// A single-producer/single-consumer byte ring.
///
/// @see the file comment for the threading model, the ordering argument, and
/// the misuse this type does not catch.
///
/// **Context.** Safe from interrupt context on the producer or the consumer side
/// separately — operations never block, allocate, or lock. A producer *and* a
/// consumer inside the same NMI handler would break the single-producer rule.
///
/// **Not caught, in addition to the above:** self-aliasing. `push(readable_span())`
/// on a single-threaded ring is a forward byte loop over overlapping storage, so
/// it silently produces wrong data rather than trapping.
///
/// **Not yet the datapath shape.** The two indices share a cache line, so a
/// producer and a consumer on different cores ping-pong it, and there is no bulk
/// operation: one call moves at most one contiguous run, and a doorbell per run
/// is not the one-per-burst the throughput target assumes. Padding the indices
/// and a batch cursor are separate work; `tests/layout.cpp` pins the unpadded
/// layout so moving to padded indices is a deliberate change, not a silent one.
class RingBuffer
{
public:
    /// Wraps caller-provided storage.
    ///
    /// @param buffer the backing storage; its size must be a nonzero power of two
    /// @pre `buffer.size()` is a nonzero power of two
    /// @note A violated precondition traps. The requirement is checked here
    /// rather than by `static_assert` because the size is a runtime value: the
    /// storage is caller-provided, so there is no compile-time capacity to
    /// assert against.
    explicit RingBuffer(Span<u8> buffer) noexcept
        : m_buffer(buffer), m_capacity(buffer.size()), m_mask(buffer.size() - 1), m_head(0),
          m_tail(0)
    {
        if (!is_power_of_two(m_capacity))
        {
            contract_violation();
        }
    }

    RingBuffer(RingBuffer const&)                    = delete;
    auto operator=(RingBuffer const&) -> RingBuffer& = delete;

    /// @return the usable capacity in bytes, a nonzero power of two
    [[nodiscard]] auto capacity() const noexcept -> usize
    {
        return m_capacity;
    }

    /// Copies as much of `input` as fits and publishes it.
    ///
    /// Never blocks and never rejects partially: the accepted prefix is copied,
    /// the return value says how long it was, and the caller retries the rest.
    ///
    /// @param input the bytes to write
    /// @return the number of bytes accepted, from `0` to `input.size()`
    [[nodiscard]] auto push(Span<u8 const> input) noexcept -> usize
    {
        usize const head  = m_head.load(Order::Relaxed);  // producer owns the write index
        usize const tail  = m_tail.load(Order::Acquire);  // observe freed space
        usize const space = m_capacity - detail::saturating_sub(head, tail);
        usize const count = input.size() < space ? input.size() : space;
        if (count == 0)
        {
            return 0;
        }

        usize const start = head & m_mask;
        usize const first = m_capacity - start;
        usize const chunk = count < first ? count : first;
        copy_bytes(m_buffer.data() + start, input.data(), chunk);
        if (count > chunk)
        {
            copy_bytes(m_buffer.data(), input.data() + chunk, count - chunk);
        }
        m_head.store(head + count, Order::Release);  // publish the bytes just written
        return count;
    }

    /// Copies out as much as `output` can hold and frees it.
    ///
    /// @param output the destination
    /// @return the number of bytes read, from `0` to `output.size()`
    [[nodiscard]] auto pop(Span<u8> output) noexcept -> usize
    {
        usize const tail      = m_tail.load(Order::Relaxed);  // consumer owns the read index
        usize const head      = m_head.load(Order::Acquire);  // observe published bytes
        usize const available = detail::saturating_sub(head, tail);
        usize const count     = output.size() < available ? output.size() : available;
        if (count == 0)
        {
            return 0;
        }

        usize const start = tail & m_mask;
        usize const first = m_capacity - start;
        usize const chunk = count < first ? count : first;
        copy_bytes(output.data(), m_buffer.data() + start, chunk);
        if (count > chunk)
        {
            copy_bytes(output.data() + chunk, m_buffer.data(), count - chunk);
        }
        m_tail.store(tail + count, Order::Release);  // publish the freed space
        return count;
    }

    /// @return the number of bytes available to read
    /// @note `Relaxed` on purpose: this is a sizing query, and a stale index is
    /// conservative because both indices only increase -- a stale read reports
    /// less data than exists, never more. The acquire that publishes bytes is
    /// taken by `pop` and `readable_span` immediately before touching storage.
    [[nodiscard]] auto readable() const noexcept -> usize
    {
        usize const head = m_head.load(Order::Relaxed);
        usize const tail = m_tail.load(Order::Relaxed);
        return detail::saturating_sub(head, tail);
    }

    /// @return the number of bytes a push could accept
    /// @note Same argument as `readable`: advisory, and staleness is
    /// conservative for a bound.
    [[nodiscard]] auto writable() const noexcept -> usize
    {
        usize const head = m_head.load(Order::Relaxed);
        usize const tail = m_tail.load(Order::Relaxed);
        return detail::saturating_sub(m_capacity, detail::saturating_sub(head, tail));
    }

    /// @return whether no bytes are available to read
    [[nodiscard]] auto empty() const noexcept -> bool
    {
        return readable() == 0;
    }

    /// @return whether no bytes can be written
    [[nodiscard]] auto full() const noexcept -> bool
    {
        return writable() == 0;
    }

    /// Borrows the next contiguous run of free storage.
    ///
    /// The run stops at the wrap, so it may be shorter than `writable()`. Write
    /// up to its length, then call `commit` with the number of bytes actually
    /// written.
    ///
    /// @return a writable view into the ring, `0` bytes long when full
    /// @pre caller is the producer
    [[nodiscard]] auto writable_span() noexcept -> Span<u8>
    {
        usize const head  = m_head.load(Order::Relaxed);
        usize const tail  = m_tail.load(Order::Acquire);
        usize const space = m_capacity - detail::saturating_sub(head, tail);
        usize const start = head & m_mask;
        usize const first = m_capacity - start;
        usize const count = space < first ? space : first;
        return Span<u8>(m_buffer.data() + start, count);
    }

    /// Publishes the first `count` bytes of the last `writable_span`.
    ///
    /// @param count the number of bytes written into the borrowed run
    /// @pre caller is the producer; `count` no larger than the borrowed run
    /// @note Traps only when `count` exceeds the free space, which would break
    /// the ring's used-count invariant. A `count` larger than the borrowed run
    /// but still within the free space is not caught.
    auto commit(usize count) noexcept -> void
    {
        // The bound check only needs a bound: a stale (smaller) tail makes the
        // free space look smaller, so the check stays conservative. The release
        // store below is the publication edge.
        usize const head = m_head.load(Order::Relaxed);
        usize const tail = m_tail.load(Order::Relaxed);
        if (count > m_capacity - detail::saturating_sub(head, tail))
        {
            contract_violation();
        }
        m_head.store(head + count, Order::Release);
    }

    /// Borrows the next contiguous run of readable storage.
    ///
    /// The run stops at the wrap, so it may be shorter than `readable()`. Read
    /// it, then call `release` with the number of bytes consumed. Any write
    /// through this view is consumed by the reader and must finish before
    /// `release`; the producer may overwrite the bytes once they are released.
    ///
    /// @return a view of the readable bytes, `0` bytes long when empty
    /// @pre caller is the consumer
    [[nodiscard]] auto readable_span() noexcept -> Span<u8>
    {
        usize const tail      = m_tail.load(Order::Relaxed);
        usize const head      = m_head.load(Order::Acquire);
        usize const available = detail::saturating_sub(head, tail);
        usize const start     = tail & m_mask;
        usize const first     = m_capacity - start;
        usize const count     = available < first ? available : first;
        return Span<u8>(m_buffer.data() + start, count);
    }

    /// Frees the first `count` bytes of the last `readable_span`.
    ///
    /// @param count the number of bytes consumed
    /// @pre caller is the consumer; `count` no larger than the borrowed run
    /// @note Traps when `count` exceeds `readable()`, which would make the read
    /// index overtake the write index and break the used-count invariant. A
    /// `count` larger than the borrowed run but still within `readable()` is not
    /// caught.
    auto release(usize count) noexcept -> void
    {
        // As in `commit`: a stale (smaller) head reports less readable data, so
        // the bound stays conservative. The release store is the publication.
        usize const tail = m_tail.load(Order::Relaxed);
        usize const head = m_head.load(Order::Relaxed);
        if (count > detail::saturating_sub(head, tail))
        {
            contract_violation();
        }
        m_tail.store(tail + count, Order::Release);
    }

private:
    /// Copies `count` bytes without a hosted `memcpy`.
    ///
    /// @param dest the destination
    /// @param source the source
    /// @param count the number of bytes
    /// @note A loop, not `__builtin_memcpy`: the builtin may lower to a hosted
    /// `memcpy` call, and `check-freestanding` requires the header to reference
    /// no such symbol. The compiler is free to widen this loop for a run it can
    /// size.
    static auto copy_bytes(u8* dest, u8 const* source, usize count) noexcept -> void
    {
        for (usize index = 0; index < count; ++index)
        {
            dest[index] = source[index];
        }
    }

    Span<u8> m_buffer;     ///< the caller's storage; not owned
    usize m_capacity;      ///< `m_buffer.size()`, a nonzero power of two
    usize m_mask;          ///< `m_capacity - 1`; masks an index to a slot
    Atomic<usize> m_head;  ///< bytes written, monotonic; producer-owned
    Atomic<usize> m_tail;  ///< bytes read, monotonic; consumer-owned
};

// sizeof needs the class complete, so the layout claim lives here: buffer,
// capacity, mask, then the two indices. Reordering members is otherwise
// invisible to every test.
static_assert(sizeof(RingBuffer) == sizeof(Span<u8>) + 4 * sizeof(usize),
              "layout: buffer, capacity, mask, then the two indices");
}  // namespace dreadstd::core
