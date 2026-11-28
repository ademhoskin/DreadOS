#pragma once

/// @file panic.hpp
/// @brief Unrecoverable failure: report through a hook, then halt.
///
/// `panic(message, where)` is the one termination path in dreadstd that carries a
/// diagnosis. It calls the installed `panic_hook` with the message and a
/// `SourceLocation`, then stops through `platform::halt()`. There is no
/// recovery: a panic returns from neither call.
///
/// **NMI-safe by construction.** Installing a hook is one store to a
/// `constinit` pointer, reporting is one load and one indirect call, and the
/// path allocates nothing, takes no lock and formats nothing. The message is a
/// `StrView` over the caller's bytes, so it is not copied; the location's
/// strings are the compiler's static storage. A hook that allocates, locks or
/// formats through a shared buffer breaks that, so it is the hook's stated
/// contract instead of a check.
///
/// **No hook installed still halts.** The hook is a diagnostic, not the
/// mechanism: `panic` calls it when it is there and calls `platform::halt()`
/// either way. A kernel that installs nothing still dies at the failure rather
/// than falling off the end of a `[[noreturn]]` function.
///
/// **`SourceLocation` is dreadstd's own.** `<source_location>` is a hosted header,
/// and a freestanding header may not include it, so this one is a file, a line
/// and a function: three words filled at the call site by `__builtin_FILE`,
/// `__builtin_LINE` and `__builtin_FUNCTION` through a default argument. The
/// strings are NUL-terminated compiler static storage, not copies.
///
/// @unc Nothing verifies that a hook returns without
/// having stopped the machine, or that a hook is installed before the first
/// panic: an empty slot is a valid state, so a panic before the platform's
/// console exists reports nothing and halts with only the fact of the failure.
/// The install is one store and the read is one load, with no atomic between
/// them, so installing a hook while another CPU is panicking is a data race on
/// the pointer; the contract is that the hook is installed once, before any
/// context that can panic. The hook is given a view over the caller's message
/// bytes and the compiler's location strings, and nothing tracks their
/// lifetime: a hook that stores the view rather than reading it has stored a
/// dangling pointer. `where` is the call site's, not the failing condition's --
/// a report points at the `panic` call, not at the state that caused it -- and
/// the exact contents of `__builtin_FUNCTION()` are the compiler's spelling of
/// the enclosing function, which a debug build and a release build may differ
/// in. Nothing here symbolises a stack, dumps registers or stops the other
/// CPUs; that is the platform's panic handler, on the far side of the hook.

#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/platform.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/txt/str_view.hpp>

namespace dreadstd::core
{
using dreadstd::txt::StrView;
/// Where a value was produced or a failure was raised.
///
/// Three compiler-supplied facts about one source line: the NUL-terminated file
/// name, the line number and the NUL-terminated enclosing function name. Build
/// it with `SourceLocation::current()`, which is also the default argument of
/// `panic`, so an ordinary call site names itself.
struct SourceLocation
{
    char const* file;      ///< the source file, as `__builtin_FILE()` spells it
    u32 line;              ///< the 1-based line number in that file
    char const* function;  ///< the enclosing function, as `__builtin_FUNCTION()` spells it

    /// The location of the call site.
    ///
    /// Every parameter is defaulted from a compiler builtin, and a default
    /// argument is evaluated where the call is written, so `current()` in
    /// `panic`'s default argument yields the `panic` call site's file, line and
    /// function rather than this header's.
    ///
    /// @param file the file name, `__builtin_FILE()` at the call site
    /// @param line the line number, `__builtin_LINE()` at the call site
    /// @param function the function name, `__builtin_FUNCTION()` at the call site
    /// @return the location those parameters describe
    [[nodiscard]] static constexpr auto
    current(char const* file = __builtin_FILE(), u32 line = static_cast<u32>(__builtin_LINE()),
            char const* function = __builtin_FUNCTION()) noexcept -> SourceLocation
    {
        return SourceLocation{.file = file, .line = line, .function = function};
    }
};

/// What a panic reports through, and nothing more.
///
/// @param message the caller's bytes, not copied and not owned
/// @param where the `panic` call site
/// @note `noexcept` because the call is the last thing before a halt: a hook
/// that can fail has no error channel here, and this library has no exception
/// path to unwind.
using panic_hook = void (*)(StrView message, SourceLocation where) noexcept;

namespace detail
{
/// The installed hook, or null when the platform has installed none.
///
/// `constinit` so installation is a store and not a constructor, and `inline`
/// so every translation unit that panics reads the same pointer. It is not
/// atomic: the contract is one install before any context that can panic, which
/// is what makes the read one instruction on the report path.
inline constinit panic_hook g_panic_hook = nullptr;
}  // namespace detail

/// Installs the function `panic` reports through.
///
/// @param hook the reporter, or null to remove the installed one
/// @post a later `panic` calls `hook` before halting
/// @note One store, so it is safe to call from any context that can also call
/// `panic`. It is not synchronised with a panic already in flight; install once,
/// before the console exists, rather than racing the first failure.
inline auto set_panic_hook(panic_hook hook) noexcept -> void
{
    detail::g_panic_hook = hook;
}

/// Reports an unrecoverable failure and stops the machine.
///
/// @param message the diagnosis; borrowed, not copied or allocated
/// @param where the call site, by default
/// @post the installed hook has been called if there is one, and
/// `platform::halt()` has been reached; this function does not return
/// @note The default argument is what makes the location the caller's: it is
/// evaluated at the call site, so `panic("bad state")` names the line it is
/// written on.
[[noreturn]] inline auto panic(StrView message,
                               SourceLocation where = SourceLocation::current()) noexcept -> void
{
    panic_hook const hook = detail::g_panic_hook;
    if (hook != nullptr)
    {
        hook(message, where);
    }
    platform::halt();
}

/// Routes a violated contract through the panic path, with a location.
///
/// `where` is the failing check's location; the argument is documented on the
/// declaration in `contract.hpp`, because Doxygen reads both overloads as one
/// member.
///
/// @post `panic` has reported `"contract violation"` and halted
/// @note Declared in `contract.hpp` and defined here because the definition
/// needs the message type and the panic path; the no-argument overload there
/// keeps trapping without a message.
[[noreturn]] inline auto contract_violation(SourceLocation where) noexcept -> void
{
    panic(StrView{"contract violation"}, where);
}
}  // namespace dreadstd::core
