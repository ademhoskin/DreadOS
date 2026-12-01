#pragma once

/// @file descriptor.hpp
/// @brief A NIC descriptor ring: fixed extent, caller-defined descriptors, one
/// cache miss per packet.
///
/// A `DescriptorRing<D>` is a fixed-extent ring of `D` descriptors over
/// caller-owned storage, plus three counters. `D` is the caller's -- a
/// virtio-net split-ring entry, an mmap'd device WQE, whatever the hardware
/// documents -- and the ring only moves the counters: `acquire()` hands out the
/// next free descriptor, `publish(n)` makes the last `n` of them visible to the
/// device, `ready()` hands out the next descriptor the device filled, and
/// `consume(n)` returns `n` slots to the free side.
///
/// **A burst is N acquires and one publish.** A descriptor handed out but not
/// yet published is staged: it is reserved against a second `acquire`,
/// invisible to the consumer, and released to the device by the one `publish`
/// at the end of the burst. That keeps a burst at one doorbell: the caller
/// writes 32 descriptors, publishes once, and rings once.
///
/// **One descriptor cache miss per packet.** Every `acquire` and `ready`
/// prefetches the descriptor *after* the one it returns, so the line the next
/// packet needs is already in flight while the caller works on this one. That
/// is the whole mechanism: the descriptor is touched once per packet, and the
/// prefetch overlaps its miss with the packet it does not belong to.
///
/// **Capacity.** A runtime value, so the power-of-two requirement is a trapping
/// constructor rather than a `static_assert` that would push the extent into
/// the type; a slot is `index & (capacity - 1)` and the indices are
/// free-running, only ever added to and masked. `capacity` slots all carry a
/// descriptor -- there is no sacrificial slot, unlike a ring that tells full
/// from empty by leaving one free -- and the used count is the difference of
/// two indices.
///
/// **One owner core, no atomics.** The peer of this ring is a *device*, not a
/// thread, so unlike `RingBuffer` the counters are plain `usize`: they are the
/// driver's own bookkeeping, and the device is told about them through a
/// doorbell the caller writes. The descriptor memory is shared with the device;
/// the counters are not. Two cores driving one ring is therefore a data race
/// this type does not arbitrate -- see `@unc` -- which is also why `check-tsan`
/// has nothing to drive here: a single-core ring has no thread interleaving to
/// report.
///
/// **Ordering to the device is the caller's.** `publish` and `consume` move a
/// counter in ordinary CPU-visible memory and stop there. Making that visible
/// to a device that is not cache-coherent needs the descriptor lines written
/// back first (`CacheMaintenance<Arch>::flush`, `cache.hpp`) and then a
/// release-ordered doorbell (`Mmio::store`, `mmio.hpp`); the reverse direction
/// needs the device's completion observed before `consume`, and an invalidate
/// before a descriptor is read. The ring performs none of these and cannot
/// check that they happened in that order.
///
/// @unc What the prefetch is worth, and what it is
/// not: a hint. The compiler may drop it, the CPU may ignore it, and even when
/// it works it only hides the *next* descriptor's miss behind this packet's
/// work. A ring polled once and then left idle hides nothing -- the line is
/// evicted before the prefetch is used -- and a descriptor that is already in
/// cache gains nothing. It prefetches one level only: the payload buffers a
/// descriptor points at are a second miss that cannot be prefetched from here,
/// because their address is only known after the descriptor is read. Nothing
/// pads or aligns `D`; a descriptor that shares a line with its neighbour costs
/// two packets per miss, and that is `D`'s layout, not the ring's. No gate here
/// counts cache misses, so "one descriptor cache miss per packet" is a claim
/// about the shape and the disassembly, not a measurement. The doorbell is the
/// caller's too: a `publish` without a flush before the doorbell hands the
/// device stale descriptors, a doorbell before the flush publishes bytes that
/// never arrived, and a `consume` before the device's completion was observed
/// frees a slot the device is still writing -- each is invisible here and only
/// the device shows it. Two producers or two consumers on different cores: no
/// atomics and no ownership token, so the race is undefined behaviour the type
/// does not detect; the same `Release`/`Acquire` counter pair and line
/// separation `RingBuffer` owns would be the caller's to add. A descriptor
/// published while the caller is still writing it, or an `acquire` whose
/// `publish` never comes: the pair is a count, not a token, so a half-written
/// descriptor is published as such and a forgotten publish reserves a slot for
/// as long as the ring lives. The storage must already hold `storage.size()`
/// live `D` objects -- the ring borrows it and never constructs or destroys
/// one, so a `D` with a non-trivial constructor is the caller's to build. And
/// the power-of-two check is made once, at construction.

#include <dreadstd/core/align.hpp>
#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::net
{
using dreadstd::core::Span;
using dreadstd::core::Unit;
using dreadstd::core::contract_violation;
using dreadstd::core::is_power_of_two;
using dreadstd::core::usize;
/// A single-owner ring of caller-defined device descriptors over caller memory.
///
/// @tparam D the descriptor type; the caller defines it, and the ring only
/// moves counters over storage that already holds live `D` objects
///
/// @see the file comment for the ordering contract with the device, and the
/// misuse this type does not catch.
///
/// @invariant `m_head >= m_tail`, `m_head - m_tail + m_staged <= m_capacity`,
/// and `m_capacity` is a nonzero power of two. Slots `[m_tail, m_head)` are
/// filled,
/// `[m_head, m_head + m_staged)` are staged, and the rest are free.
///
/// @note Non-copyable: copying the ring would fork its counters, and two sets
/// of counters over one device's descriptor memory is not a ring at all.
template<typename D> class DescriptorRing
{
public:
    /// Wraps caller-provided descriptor storage.
    ///
    /// @param storage the descriptors, already constructed; the ring borrows
    /// them and the caller keeps them alive
    /// @pre `storage.size()` is a nonzero power of two
    /// @post every slot is free and none is filled
    /// @note A violated precondition traps. The requirement is checked here and
    /// not by `static_assert` because the extent is a runtime value, which is
    /// what lets the device's ring size be configured before the ring is built.
    explicit DescriptorRing(Span<D> storage) noexcept
        : m_slots{storage}, m_capacity{storage.size()},
          m_mask{storage.size() - 1}
    {
        if (!is_power_of_two(m_capacity))
        {
            contract_violation();
        }
    }

    DescriptorRing(DescriptorRing const&)                    = delete;
    auto operator=(DescriptorRing const&) -> DescriptorRing& = delete;

    /// @return the number of descriptors the storage holds
    [[nodiscard]] auto capacity() const noexcept -> usize
    {
        return m_capacity;
    }

    /// @return the number of published descriptors the consumer has not taken
    /// @note Staged descriptors are not counted: the device cannot see them
    /// yet.
    [[nodiscard]] auto filled() const noexcept -> usize
    {
        return m_head - m_tail;
    }

    /// @return the number of descriptors `acquire` can hand out
    /// @note A staged descriptor is spent: it is reserved for the caller that
    /// acquired it until `publish`, so it is not offered twice.
    [[nodiscard]] auto vacant() const noexcept -> usize
    {
        return m_capacity - filled() - m_staged;
    }

    /// @return whether no descriptor is published
    [[nodiscard]] auto empty() const noexcept -> bool
    {
        return m_head == m_tail;
    }

    /// @return whether no descriptor can be acquired: none is free and none is
    /// merely staged away from the free side
    [[nodiscard]] auto full() const noexcept -> bool
    {
        return vacant() == 0;
    }

    /// Borrows the next free descriptor and prefetches the one after it.
    ///
    /// The descriptor is not visible to the device until `publish` covers it,
    /// so the caller may write it in place in whatever order the hardware's
    /// format requires.
    ///
    /// @return the free descriptor, or `nullptr` when `vacant()` is `0`
    /// @pre the caller is the producer
    /// @post on success, `vacant()` has shrunk by one and `filled()` is
    /// unchanged
    [[nodiscard]] auto acquire() noexcept -> D*
    {
        if (full())
        {
            return nullptr;
        }
        usize const slot{m_head + m_staged};
        // The slot the next call hands out, so its miss overlaps this packet's
        // work. Read-for-ownership: the producer is about to write it, and the
        // masked index keeps the address inside the caller's storage.
        __builtin_prefetch(
            static_cast<void const*>(m_slots.data() + ((slot + 1) & m_mask)), 1,
            3);
        ++m_staged;
        return m_slots.data() + (slot & m_mask);
    }

    /// Publishes the last `count` descriptors `acquire` handed out.
    ///
    /// This is the burst boundary: the staged descriptors become the device's,
    /// and one `publish` per burst is what keeps the doorbell count at one.
    ///
    /// @param count the number of staged descriptors to publish
    /// @pre the caller is the producer; `count <=` the number staged, which is
    /// what successive `acquire` calls have taken without a `publish`
    /// @note A violated precondition traps: publishing more than was acquired
    /// would move the write index past descriptors the caller never wrote.
    /// Moving the index is all this does -- the flush and the doorbell are the
    /// caller's.
    auto publish(usize count) noexcept -> Unit
    {
        if (count > m_staged)
        {
            contract_violation();
        }
        m_head   += count;
        m_staged -= count;
        return Unit{};
    }

    /// Borrows the next descriptor the device filled and prefetches the one
    /// after it.
    ///
    /// @return the filled descriptor, or `nullptr` when `empty()`
    /// @pre the caller is the consumer, and the device's writes to this
    /// descriptor have been observed
    /// @note The pointer is mutable: an RX descriptor is read for its length
    /// and its buffer, then re-armed for the device, which is `consume`
    /// followed by `acquire`, not a write through this view before the slot is
    /// released.
    [[nodiscard]] auto ready() noexcept -> D*
    {
        if (empty())
        {
            return nullptr;
        }
        // The next filled slot: the descriptor for the packet after this one,
        // so its miss lands while the caller processes this packet. A plain
        // read, because the device wrote it.
        __builtin_prefetch(
            static_cast<void const*>(m_slots.data() + ((m_tail + 1) & m_mask)),
            0, 3);
        return m_slots.data() + (m_tail & m_mask);
    }

    /// Frees the last `count` descriptors `ready` handed out.
    ///
    /// @param count the number of descriptors processed since the last consume
    /// @pre the caller is the consumer; `count <= filled()`
    /// @note A violated precondition traps: a read index ahead of the write
    /// index would make the used count wrap to a huge value.
    auto consume(usize count) noexcept -> Unit
    {
        if (count > filled())
        {
            contract_violation();
        }
        m_tail += count;
        return Unit{};
    }

private:
    Span<D> m_slots;   ///< the caller's descriptors; not owned
    usize m_capacity;  ///< `m_slots.size()`, a nonzero power of two
    usize m_mask;      ///< `m_capacity - 1`; masks an index to a slot
    usize m_head{};    ///< descriptors published, monotonic; producer-owned
    usize m_tail{};    ///< descriptors consumed, monotonic; consumer-owned
    usize m_staged{};  ///< acquired but not yet published; producer-owned
};
}  // namespace dreadstd::net
