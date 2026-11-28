#pragma once

/// @file irq.hpp
/// @brief Masking interrupts for a scope, through a caller-supplied architecture.
///
/// dreadstd names no interrupt register and no instruction set, so the caller supplies `Arch`, two
/// static functions: `disable()` masking interrupts and returning the previous state as a `u64`,
/// and `restore(state)` putting it back. The kernel supplies `Arch`; the library supplies the
/// scope.
///
/// **Restore happens exactly once, in reverse nesting order.** An `IrqGuard` is neither copyable
/// nor movable, so one destructor restores one state and no path can restore it twice or not at
/// all. A nested guard's `disable()` means `restore` must put back exactly what it returned: a
/// plain unmask would re-enable interrupts under the outer guard.
///
/// **Context:** usable in interrupt and NMI context, since the constructor and destructor call
/// `Arch` only, with no lock, allocation or branch of their own. An `Arch` that blocks would break
/// that, so it is `Arch`'s stated contract instead of a check.
///
/// @unc Nothing verifies that interrupts are actually
/// masked: that needs a read-back of a hardware register, which is exactly the
/// architecture knowledge this header refuses to hold. The guard also cannot
/// see intent -- a guard whose lifetime is longer than the critical section it
/// was meant to cover restores at its own scope exit, and one that is created
/// after something else already masked (or unmasked) interrupts restores a
/// state that is no longer current, because nothing here tracks who else
/// changes the mask. Pairing is per guard against its own `disable()`, not
/// against the machine.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::sync
{
using dreadstd::core::detail::is_same_v;
using dreadstd::core::u64;
/// An architecture whose interrupt state can be saved and restored.
///
/// The shape is the contract: `disable()` returns the state that was in effect
/// before it masked, and `restore(state)` puts that state back. Both are
/// `noexcept`, because a masking operation that can fail cannot be used from a
/// scope guard's destructor, and the state is exactly `u64` so no architecture
/// has to widen or narrow its own format to fit.
///
/// @tparam A the candidate architecture
template<typename A>
concept IrqArch = requires {
    { A::disable() } noexcept;
    { A::restore(u64{}) } noexcept;
    requires is_same_v<decltype(A::disable()), u64>;
};

/// Masks interrupts for its lifetime and restores the previous state at scope
/// exit.
///
/// Construct it at the top of the critical section and let the scope end it:
/// `IrqGuard<Arch> guard;`. The state the machine had before the guard is not
/// the caller's to name, which is why there is no other way to build one.
///
/// @tparam A the architecture; see `IrqArch`
template<IrqArch A> class IrqGuard
{
public:
    /// Masks interrupts and saves the state to restore.
    ///
    /// @post interrupts are masked, and the value `A::disable()` returned is
    /// held for the destructor
    IrqGuard() noexcept : m_state(A::disable())
    {
    }

    /// Restores the state `A::disable()` returned, exactly once.
    ///
    /// @post the interrupt state is the one the construction found
    ~IrqGuard() noexcept
    {
        A::restore(m_state);
    }

    /// Deleted: a second owner would restore the same state a second time.
    IrqGuard(IrqGuard const&) = delete;

    /// Deleted: see the copy constructor.
    auto operator=(IrqGuard const&) -> IrqGuard& = delete;

    /// Deleted: a moved-from guard would still restore, which is the same
    /// double restore by another spelling.
    IrqGuard(IrqGuard&&) = delete;

    /// Deleted: see the move constructor.
    auto operator=(IrqGuard&&) -> IrqGuard& = delete;

private:
    u64 m_state;  ///< what `A::disable()` returned, restored once by the destructor
};
}  // namespace dreadstd::sync
