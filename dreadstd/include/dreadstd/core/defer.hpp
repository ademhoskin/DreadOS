#pragma once

/// @file defer.hpp
/// @brief Run a callable when the scope exits.
///
/// `defer(action)` builds a `ScopeExit` that owns `action` inline and runs it exactly once: on
/// destruction, or earlier through `release()`. Exactly-once is structural — the type is move-only,
/// so there is never a second owner, and a moved-from guard is inactive.
///
/// **No allocation, no type erasure:** the callable is stored in the guard, so
/// `sizeof(ScopeExit<F>)` is `sizeof(F)` plus a `bool` and its padding, with no vtable,
/// `std::function` or heap — which is why the callable type is a template parameter.
///
/// **The callable must be `noexcept`**, since a guard runs from a destructor and this library has
/// no exception path: the constraint refuses a non-`noexcept` `operator()`, a compile error rather
/// than `std::terminate`. It must also be nothrow-move-constructible.
///
/// **`release()` runs the action early** — not `Handle::release()`, since nothing is handed back
/// and the useful early exit is "do it now"; a second `release()` and the destructor after it are
/// no-ops. There is no `dismiss()`: such a guard should not have been constructed, and a cancel
/// path is a conditional every call site would reimplement.
///
/// @unc Nothing tracks the lifetime of the objects the
/// callable captures: a guard that outlives its captures runs against dangling
/// references, exactly as a hand-written call at the same point would. Nothing
/// checks that the action matches the resource it is meant to undo, and no
/// typestate marks a guard as spent -- calling `release()` twice is a no-op,
/// not an error. A `panic`, a trap or a `longjmp` does not run destructors, so
/// no guard runs on those paths. The action itself may block, lock or touch
/// hardware; the guard adds no policy around it, so it is as safe in IRQ or
/// NMI context as the action is.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/detail/utility.hpp>

namespace dreadstd::core
{
using dreadstd::core::detail::exchange;
using dreadstd::core::detail::forward;
using dreadstd::core::detail::is_same_v;
using dreadstd::core::detail::move;
using dreadstd::core::detail::remove_cv_t;
using dreadstd::core::detail::remove_reference_t;
/// A scope guard that runs its callable exactly once.
///
/// Construct through `defer(action)`; the deduction guide also lets
/// `ScopeExit guard{action}` name the callable type directly. The type is
/// move-only and not move-assignable: a closure type is not assignable, and an
/// assignment would have to decide what happens to the action already held.
///
/// @tparam F the callable type, `void() noexcept` and nothrow move
/// constructible
template<typename F>
    requires requires(F& callable, F&& source) {
        { callable() } noexcept;
        { F(static_cast<F&&>(source)) } noexcept;
    }
class ScopeExit
{
public:
    /// A guard cannot be copied: it is the only owner of the action.
    ScopeExit(ScopeExit const&) = delete;

    /// A guard cannot be copy-assigned, for the same reason.
    auto operator=(ScopeExit const&) -> ScopeExit& = delete;

    /// A guard cannot be move-assigned: an assignment would have to choose
    /// whether the action already held runs or is dropped.
    auto operator=(ScopeExit&&) -> ScopeExit& = delete;

    /// Adopts a callable.
    ///
    /// @tparam G the argument type; its decay must be `F`
    /// @param callable the action to run at scope exit, moved or copied in
    /// @post the guard is active and owns the action
    template<typename G>
        requires is_same_v<remove_cv_t<remove_reference_t<G>>, F> && requires(G&& source) {
            { F(static_cast<G&&>(source)) } noexcept;
        }
    explicit constexpr ScopeExit(G&& callable) noexcept : m_callable(forward<G>(callable))
    {
    }

    /// Takes the callable from `other`, which is left inactive.
    ///
    /// @param other the guard to move from
    /// @post `other` is inactive and its destructor runs nothing
    constexpr ScopeExit(ScopeExit&& other) noexcept
        : m_callable(move(other.m_callable)), m_active(exchange(other.m_active, false))
    {
    }

    /// Runs the action if it has not run yet.
    ~ScopeExit() noexcept
    {
        run();
    }

    /// Runs the action now, at most once.
    ///
    /// @post the guard is inactive; the destructor runs nothing
    /// @note Not `[[nodiscard]]` and not a query: it performs the action.
    constexpr auto release() noexcept -> void
    {
        run();
    }

private:
    /// The one place the action is invoked, so the active flag is cleared
    /// before the call: an action that re-enters this guard sees it inactive.
    constexpr auto run() noexcept -> void
    {
        if (m_active)
        {
            m_active = false;
            m_callable();
        }
    }

    F m_callable;          ///< the action, stored inline
    bool m_active = true;  ///< false after a move or a run
};

/// Builds a `ScopeExit` for `callable`.
///
/// @tparam F the deduced argument type; the guard stores its decay
/// @param callable the action to run at scope exit, `noexcept` and moved in
/// @return a guard owning the action
/// @note `[[nodiscard]]` because a discarded guard runs the action immediately
/// and leaves nothing behind, which is almost never what the call site meant.
template<typename F>
    requires requires(F& callable) {
        { callable() } noexcept;
    }
[[nodiscard]] constexpr auto defer(F&& callable) noexcept
    -> ScopeExit<remove_cv_t<remove_reference_t<F>>>
{
    return ScopeExit{forward<F>(callable)};
}

/// Deduces the callable type from the constructor argument, so
/// `ScopeExit guard{action}` works without naming the closure type.
///
/// @tparam F the deduced argument type
template<typename F>
    requires requires(F& callable) {
        { callable() } noexcept;
    }
ScopeExit(F&&) -> ScopeExit<remove_cv_t<remove_reference_t<F>>>;
}  // namespace dreadstd::core
