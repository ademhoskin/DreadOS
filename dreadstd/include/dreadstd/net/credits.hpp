#pragma once

/// @file credits.hpp
/// @brief A bounded count of send slots: the datapath's only backpressure.
///
/// `Credits<N>` is one `Atomic<usize>` and its compile-time capacity.
/// `try_acquire(n)` takes `n` credits or reports that it cannot, `release(n)`
/// returns them, `available()` reads the count. Nothing allocates, blocks or
/// queues.
///
/// **At-most-once delivery is the contract (design D5).** A message dropped for
/// want of a credit is gone: there is no retry queue, no timer that resurrects
/// it, and no record that it existed. Exactly-once would need retransmission
/// state the library does not own, so a caller that cannot afford to lose a
/// message has to keep its own copy; the type only decides whether a send may
/// happen now.
///
/// **Threading: any number of acquirers and releasers.** The counter is one
/// atomic word and both operations are read-modify-write loops, so they
/// serialise against each other without a lock. A failed `try_acquire` is a
/// value, not a wait: the loop retries only when another thread's operation
/// landed in between, never to give time a chance to change something.
///
/// **Ordering: `Relaxed` everywhere.** A credit orders nothing else: the
/// message bytes travel through a `RingBuffer`, whose indices already carry the
/// release/acquire edges, and a credit is only permission to use them. Paying
/// `AcqRel` here would add a barrier per send to order data this type never
/// touches.
///
/// **Panic and IRQ.** Every operation is one atomic read-modify-write on a
/// naturally aligned word: no lock, no allocation, no call, so any context may
/// use it. Interrupts are not masked, so a try-acquire from an IRQ handler is
/// safe while the thread side polls.
///
/// **Layout.** One `Atomic<usize>`: `sizeof(Credits<N>) == sizeof(usize)` for
/// every `N`, asserted in `tests/layout.cpp`. `N` is a compile-time bound, not
/// storage.
///
/// @unc Over-release is not detected. `release(n)` adds without checking that
/// the count stays within `N`, because the bound is a template argument and the
/// counter is one word: a caller that returns a credit it never took hands out
/// more send slots than the peer's ring can hold, and the first
/// `Endpoint::send` that cannot fit its message traps on the short push.
/// Nothing ties a `Credits<N>` to a particular `Endpoint`: sharing one counter
/// between two endpoints, or between two peers, produces a count that neither
/// bound describes. And a credit says nothing about whether the receiver is
/// alive -- a credit held against a dead peer is simply never returned.

#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/sync/atomic.hpp>

namespace dreadstd::net
{
using dreadstd::core::Unit;
using dreadstd::core::usize;
using dreadstd::sync::Atomic;
using dreadstd::sync::Order;
namespace detail
{
/// The counter behind `Credits<N>`: one word of unspent credits, no bound
/// stored.
///
/// Non-template so `Endpoint` can hold one reference; a templated credit type
/// would add a third endpoint parameter for a bound checked once, at
/// construction.
class CreditCounter
{
public:
    /// @param initial the number of credits available at the start
    constexpr explicit CreditCounter(usize initial) noexcept
        : m_available{initial}
    {
    }

    CreditCounter(CreditCounter const&)                    = delete;
    auto operator=(CreditCounter const&) -> CreditCounter& = delete;

    /// Takes `count` credits, or takes none.
    ///
    /// @param count how many credits to take; `0` takes nothing and succeeds
    /// @return whether all `count` credits were taken
    /// @note The compare-exchange loop is not a wait: it retries only when
    /// another thread's acquire or release landed between the load and the
    /// exchange, so it retries at most once per competing operation.
    [[nodiscard]] auto try_acquire(usize count) noexcept -> bool
    {
        usize current{m_available.load_relaxed()};
        while (current >= count)
        {
            if (m_available.compare_exchange(current, current - count,
                                             Order::Relaxed, Order::Relaxed))
            {
                return true;
            }
        }
        return false;
    }

    /// Returns `count` credits.
    ///
    /// @param count how many credits to return
    /// @note Unchecked against the capacity; see the file comment.
    auto release(usize count) noexcept -> Unit
    {
        (void)m_available.fetch_add(count, Order::Relaxed);
        return Unit{};
    }

    /// @return the credits unspent at this instant
    /// @note Advisory: the value is a snapshot, and another thread may have
    /// taken or returned credits before the caller acts on it.
    [[nodiscard]] auto available() const noexcept -> usize
    {
        return m_available.load_relaxed();
    }

private:
    Atomic<usize>
        m_available;  ///< credits not yet taken; `Relaxed` on every operation
};
}  // namespace detail

/// `N` send credits, none of which can be conjured: `try_acquire` is the only
/// way in and `release` is the only way back.
///
/// Only the capacity is in the type: the count is a runtime value, so two
/// `Credits<8>` objects may hold different numbers of unspent credits, and `N`
/// exists so a mismatched `Endpoint` capacity is a visible number at the
/// declaration rather than a comment.
///
/// @tparam N the credit count, at least 1
///
/// @note The operations are the inherited `try_acquire`, `release` and
/// `available`; this type adds the compile-time bound and its constructor.
template<usize N> class Credits final : public detail::CreditCounter
{
    static_assert(N > 0,
                  "a credit count of zero means no send can ever succeed");

public:
    /// Every credit available.
    ///
    /// @post `available() == N`
    constexpr Credits() noexcept : detail::CreditCounter{N}
    {
    }

    /// @return `N`, the number of credits this type was declared with
    /// @note A compile-time constant, so an `Endpoint`'s sizing requirement can
    /// be checked in a `static_assert` at the call site.
    [[nodiscard]] static constexpr auto capacity() noexcept -> usize
    {
        return N;
    }
};
}  // namespace dreadstd::net
