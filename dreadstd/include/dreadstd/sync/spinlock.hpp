#pragma once

/// @file spinlock.hpp
/// @brief A test-and-set lock: acquire, release, and an interrupt-safe pair.
///
/// One `Atomic<bool>`, taken with an acquire exchange that reports whether it
/// was already held and released with a release store; the spin loop loads
/// relaxed so a waiter does not invalidate the holder's line. It is never fair
/// and records no owner, which is what makes it usable in an interrupt handler.
/// `lock()` spins, so it is never on the panic path; `try_lock()` is.
/// `lock_irqsave`/`unlock_irqsave` pair the lock with
/// `Arch::disable()`/`restore(state)` through `IrqArch`, disabling before
/// locking and restoring only after unlocking.
///
/// @unc Re-entrance: test-and-set cannot see who holds it,
/// so a second `lock()` from the thread that already holds it spins forever,
/// and nothing here costs a word to detect that. `unlock()` is public, so a
/// missing or duplicated unlock on an error path is the caller's to get right;
/// the RAII pairing is `Locked<T>`, and nothing forces a raw `lock()` through
/// it. Lock order between two spinlocks is not tracked either: the deadlock it
/// causes is a design bug, not a runtime one. And interrupt safety is only what
/// the pairing gives -- masking through one lock while holding another, or
/// freeing the memory a held lock lives in, is invisible here.

#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/sync/atomic.hpp>
#include <dreadstd/sync/irq.hpp>

namespace dreadstd::sync
{
using dreadstd::core::u64;
using dreadstd::core::Unit;
/// A spin lock over one atomic flag.
///
/// Non-copyable: two locks over one flag would each believe they own it.
class Spinlock
{
public:
    /// An unlocked lock.
    constexpr Spinlock() noexcept = default;

    /// Deleted: copying would give two objects one flag to interpret.
    Spinlock(Spinlock const&) = delete;

    /// Deleted: see the copy constructor.
    auto operator=(Spinlock const&) -> Spinlock& = delete;

    /// Spins until the lock is acquired, then returns holding it.
    ///
    /// @pre the calling thread does not already hold this lock
    /// @post the lock is held, and everything the previous holder released is
    /// visible
    /// @note Never on a panic path: this waits, and a panic path may not.
    /// @note The inner loop is the test-and-test-set form: a waiting core reads
    /// the flag relaxed so the holding core keeps the line shared, and only the
    /// exchange that succeeds pays for the cache line to move.
    auto lock() noexcept -> Unit
    {
        while (!try_lock())
        {
            while (m_held.load_relaxed())
            {
            }
        }
        return Unit{};
    }

    /// Attempts the lock without waiting.
    ///
    /// @return whether the lock is now held; `false` means it was already taken
    /// and this call changed nothing
    /// @note The primitive `lock()` is written over, and the one a panic path
    /// or a contract violation uses: it never waits, so a failure to acquire is
    /// a value and not a hang.
    [[nodiscard]] auto try_lock() noexcept -> bool
    {
        return !m_held.exchange(true, Order::Acquire);
    }

    /// Releases the lock.
    ///
    /// @pre the calling thread holds this lock
    /// @post the lock is free, and every write in the critical section is
    /// visible to the next holder
    auto unlock() noexcept -> Unit
    {
        m_held.store(false, Order::Release);
        return Unit{};
    }

    /// Masks interrupts and then acquires the lock.
    ///
    /// @tparam A the architecture; see `IrqArch`
    /// @return the interrupt state, to pass to `unlock_irqsave`
    /// @pre the calling thread does not already hold this lock
    /// @post interrupts are masked and the lock is held
    /// @note Disable first, then lock: the other order leaves a window in which
    /// an interrupt handler that wants this lock spins against the interrupted
    /// thread.
    template<IrqArch A> [[nodiscard]] auto lock_irqsave() noexcept -> u64
    {
        u64 const state{A::disable()};
        lock();
        return state;
    }

    /// Releases the lock and then restores the interrupt state.
    ///
    /// @tparam A the architecture passed to the matching `lock_irqsave`
    /// @param state the value the matching `lock_irqsave` returned
    /// @pre the calling thread holds this lock, taken with `lock_irqsave<A>`
    /// @post the lock is free and the interrupt state is the one `lock_irqsave`
    /// found
    /// @note Unlock first, then restore: re-enabling interrupts while the lock
    /// is still held is exactly the deadlock `lock_irqsave` exists to prevent.
    template<IrqArch A> auto unlock_irqsave(u64 state) noexcept -> Unit
    {
        unlock();
        A::restore(state);
        return Unit{};
    }

private:
    Atomic<bool> m_held;  ///< `true` while held, `false` while free
};
}  // namespace dreadstd::sync
