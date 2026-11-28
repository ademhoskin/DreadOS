#pragma once

/// @file contract.hpp
/// @brief Termination: a trap for a violated precondition, a promise for a path that cannot be
/// reached, and the debug-only check.
///
/// `contract_violation()` traps instead of calling `std::unreachable()`: a failed precondition must
/// still execute an instruction, and a promise lets the optimizer delete the check with it (see
/// `tests/test_contract.cpp`). `unreachable()` is the opposite case — the statement before it does
/// not return, so there is no check to preserve and the promise is exactly what the optimizer
/// needs. Freestanding, and the single hook a platform overrides to report before dying — a kernel
/// puts its panic handler here.
///
/// **`DREADSTD_DEBUG_ASSERT` is a macro, and that is the point.** Its argument is *not evaluated*
/// when `NDEBUG` is defined, which no function can promise: arguments are evaluated before the
/// call, and `constexpr`/`if consteval` cannot delete one. Only the preprocessor can, so a
/// side-effecting argument costs nothing in release.
///
/// @unc A `contract_violation()` reached in production is a
/// dead machine: there is no message, no unwinding and no recovery, and nothing
/// here records which check fired -- a caller that needs a diagnosis calls the
/// `SourceLocation` overload from `panic.hpp` or registers a reporting hook
/// through the platform layer (T2.05). `DREADSTD_DEBUG_ASSERT`
/// catches nothing in a release build by design: a false expression is silently
/// accepted there, so it cannot be used for a precondition that must hold in the
/// shipped kernel -- that is a `@pre` line plus an explicit `contract_violation`
/// call. And a debug build and a release build are *different programs*: an
/// argument with side effects is evaluated in one and not the other, so an
/// expression whose meaning depends on the assert is a bug neither build
/// reports.

namespace dreadstd::core
{
/// Defined in `panic.hpp`, and incomplete here so this header does not depend on
/// the message type.
struct SourceLocation;

/// Traps on a violated runtime contract.
///
/// Reaching this means the program has already violated a precondition; there
/// is no recovery path and no allocation is performed.
[[noreturn]] inline void contract_violation() noexcept
{
    __builtin_trap();
}

/// Promises the optimizer that control cannot continue past this point.
///
/// For the code after a statement already proven not to return; it exists only to satisfy the
/// compiler. Nothing verifies the promise.
///
/// @unc Reaching it is undefined behaviour, and a false promise miscompiles the enclosing function
/// silently — the failure shape `tests/test_contract.cpp` records. Never use it for a branch that
/// an input can take; that is `contract_violation()`.
[[noreturn]] inline void unreachable() noexcept
{
    __builtin_unreachable();
}

/// Routes a violated contract through the panic path, reporting where it fired.
///
/// @param where the failing check's location
/// @post the installed panic hook has reported `"contract violation"` and
/// `platform::halt()` has been reached; this function does not return
/// @note Declared here and defined in `panic.hpp`: the definition needs the
/// message type and the panic path, and keeping this header free of both means
/// the trap above stays the whole of it. Include `panic.hpp` to call this
/// overload.
[[noreturn]] inline auto contract_violation(SourceLocation where) noexcept -> void;
}  // namespace dreadstd::core

// Both arms are parenthesised as a whole, so the expansion is one primary
// expression usable wherever a statement goes.
// clang-format off

/// Checks an invariant that only a debug build pays for.
///
/// Expands to `((void)0)` when `NDEBUG` is defined, so the argument is removed by
/// the preprocessor rather than evaluated and discarded, and need not even name a
/// declared entity. Otherwise it traps through `dreadstd::core::contract_violation` when
/// `expr` is false.
///
/// @param expr an expression convertible to `bool`; evaluated at most once
///
/// @note A macro rather than a function because the no-evaluation guarantee is
/// not expressible in a function signature; see the `@file` block.
/// @warning Use it for invariants of the *code*, not for input validation: at
/// `NDEBUG` the check does not exist. `Array::at` does not use it: a bounds check
/// that must survive into production is an explicit `contract_violation` call.
#ifdef NDEBUG
#define DREADSTD_DEBUG_ASSERT(expr) ((void)0)
#else
#define DREADSTD_DEBUG_ASSERT(expr) ((expr) ? (void)0 : ::dreadstd::core::contract_violation())
#endif
// clang-format on
