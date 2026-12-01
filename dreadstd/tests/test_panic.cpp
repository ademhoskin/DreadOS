// Tests for dreadstd::core::panic, dreadstd::core::source_location and the
// panic hook -- reporting an unrecoverable failure and stopping the machine.
//
// A panic does not return, so every case that reaches it runs in a forked
// child: the parent can wait for it and read a pipe the hook wrote through,
// which is the only way to see both "the hook ran" and "the machine stopped"
// from one run. The halt is stubbed at the bottom of this file, the way a
// platform defines it, and traps so the parent sees a signal-death rather than
// a clean exit.
//
// The location half is checked against the line the `panic` call is written on:
// the default argument is supposed to be evaluated at the call site, and a
// value captured anywhere else would make every report name panic.hpp.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/panic.hpp>
#include <dreadstd/core/platform.hpp>
#include <dreadstd/core/str_view.hpp>
#include <dreadstd/core/widths.hpp>

#include <cstdlib>

#include "death.hpp"
#include <doctest/doctest.h>
#include <sys/wait.h>
#include <unistd.h>

using dreadstd::core::contract_violation;
using dreadstd::core::SourceLocation;
using dreadstd::core::u32;

// The platform's half of `platform::halt`: this hosted test is the platform,
// and it dies the way the library expects a halt to. Declared by dreadstd,
// defined here and in tests/kernel_tu.cpp for the same reason: the library
// never defines it.
namespace dreadstd::core::platform
{
[[noreturn]] auto halt() noexcept -> Unit
{
    __builtin_trap();
}
}  // namespace dreadstd::core::platform

namespace
{
using dreadstd::core::Array;
using dreadstd::core::detail::is_same_v;
using dreadstd::core::panic;
using dreadstd::core::panic_hook;
using dreadstd::core::set_panic_hook;
using dreadstd::core::StrView;
using dreadstd::core::Unit;
using dreadstd::core::usize;

/// Room for the longest message below; a longer one is truncated, which no case
/// here relies on.
constexpr usize MESSAGE_CAPACITY{32};
constexpr usize FILE_CAPACITY{128};
constexpr usize FUNCTION_CAPACITY{64};

/// What one hook call reports, copied out so it can cross a pipe.
struct CallRecord
{
    Array<char, MESSAGE_CAPACITY> message{};
    usize message_size;
    Array<char, FILE_CAPACITY> file{};
    usize file_size;
    Array<char, FUNCTION_CAPACITY> function{};
    usize function_size;
    u32 line;
};

/// The child's write end, or -1 outside a child.
int g_pipe_write{-1};

/// The record `recording_hook` fills; one child, one call.
CallRecord g_record{};

/// Copies a view's bytes into a fixed buffer, truncating at `capacity`.
///
/// @return how many bytes were copied
auto copy_view(char* destination, usize capacity, StrView source) noexcept
    -> usize
{
    usize const count{source.size() < capacity ? source.size() : capacity};
    for (usize index{0}; index < count; ++index)
    {
        destination[index] = static_cast<char>(source[index]);
    }
    return count;
}

/// @return the length of a NUL-terminated string, terminator excluded
[[nodiscard]] auto c_string_size(char const* text) noexcept -> usize
{
    usize count{0};
    while (text[count] != '\0')
    {
        ++count;
    }
    return count;
}

/// Copies a NUL-terminated compiler string into a fixed buffer.
///
/// @return how many bytes were copied, terminator excluded
auto copy_c_string(char* destination, usize capacity,
                   char const* source) noexcept -> usize
{
    usize const size{c_string_size(source)};
    usize const count{size < capacity ? size : capacity};
    for (usize index{0}; index < count; ++index)
    {
        destination[index] = static_cast<char>(source[index]);
    }
    return count;
}

/// @return whether a recorded byte range is exactly `expected`
[[nodiscard]] auto equals(char const* text, usize size,
                          char const* expected) noexcept -> bool
{
    usize index{0};
    for (; index < size && expected[index] != '\0'; ++index)
    {
        if (text[index] != expected[index])
        {
            return false;
        }
    }
    return index == size && expected[index] == '\0';
}

/// @return whether a recorded byte range ends in `suffix`
[[nodiscard]] auto ends_with(char const* text, usize size,
                             char const* suffix) noexcept -> bool
{
    usize suffix_size{0};
    while (suffix[suffix_size] != '\0')
    {
        ++suffix_size;
    }
    if (suffix_size > size)
    {
        return false;
    }
    for (usize index{0}; index < suffix_size; ++index)
    {
        if (text[size - suffix_size + index] != suffix[index])
        {
            return false;
        }
    }
    return true;
}

/// The hook under test: records the call, then lets `panic` halt.
auto recording_hook(StrView message, SourceLocation where) noexcept -> Unit
{
    g_record = CallRecord{};
    g_record.message_size =
        copy_view(g_record.message.data(), MESSAGE_CAPACITY, message);
    g_record.file_size =
        copy_c_string(g_record.file.data(), FILE_CAPACITY, where.file);
    g_record.function_size = copy_c_string(g_record.function.data(),
                                           FUNCTION_CAPACITY, where.function);
    g_record.line          = where.line;

    ssize_t const written{write(g_pipe_write, &g_record, sizeof g_record)};
    (void)written;
    return Unit{};
}

/// What one forked run produced.
struct ChildRun
{
    CallRecord record{};          ///< what the hook wrote, when it wrote one
    bool spawned{false};          ///< whether fork produced a child
    bool record_received{false};  ///< whether a whole record crossed the pipe
    bool halted{false};           ///< whether the child died by a signal
};

/// Installs `hook`, runs `body` in a child, and reports what happened there.
///
/// @param hook the hook to install in the child, or null for none
/// @param body the code expected to panic and halt
/// @return the hook's record and whether the child halted
auto run_child(panic_hook hook, void (*body)()) -> ChildRun
{
    ChildRun result{};
    Array<int, 2> fds{-1, -1};
    if (pipe(fds.data()) != 0)
    {
        return result;
    }

    pid_t const pid{fork()};
    if (pid < 0)
    {
        close(fds[0]);
        close(fds[1]);
        return result;
    }
    result.spawned = true;

    if (pid == 0)
    {
        close(fds[0]);
        g_pipe_write = fds[1];
        set_panic_hook(hook);
        body();
        std::_Exit(0);  // reached only if the panic returned
    }

    close(fds[1]);
    ssize_t const got{read(fds[0], &result.record, sizeof result.record)};
    result.record_received =
        got >= 0 && static_cast<usize>(got) == sizeof result.record;
    close(fds[0]);

    int status{0};
    waitpid(pid, &status, 0);
    result.halted = WIFSIGNALED(status) != 0;
    return result;
}

/// The `panic` call site inside `panic_from_named_function`.
constexpr u32 NAMED_PANIC_LINE{__LINE__ + 5};

/// A named caller, so the recorded function is a name the test can compare.
void panic_from_named_function() noexcept
{
    panic("named panic");
}

/// Removes the hook in the child, so the panic must halt without reporting.
void panic_after_clearing_hook() noexcept
{
    set_panic_hook(nullptr);
    panic("unreported");
}

/// The `contract_violation` call site inside `violate_contract_with_location`.
constexpr u32 CONTRACT_LINE{__LINE__ + 5};

/// The panic path's other entry: a located contract violation.
void violate_contract_with_location() noexcept
{
    contract_violation(SourceLocation::current());
}

// The shapes are part of the contract: a hook is one function pointer, the
// report path is `noexcept`, and installing one cannot fail.
static_assert(is_same_v<panic_hook, Unit (*)(StrView, SourceLocation) noexcept>,
              "a hook is a noexcept function pointer and nothing more");
static_assert(sizeof(panic_hook) == sizeof(void*), "installation is one store");
static_assert(noexcept(panic(StrView{"x"})), "the report path cannot unwind");
static_assert(noexcept(set_panic_hook(nullptr)),
              "installing a hook cannot fail");
}  // namespace

TEST_CASE("source_location::current() names the call site")
{
    constexpr u32 CURRENT_LINE{__LINE__ + 1};
    auto const here{SourceLocation::current()};

    CHECK(here.line == CURRENT_LINE);
    REQUIRE(here.file != nullptr);
    REQUIRE(here.function != nullptr);
    CHECK(ends_with(here.file, c_string_size(here.file), "test_panic.cpp"));
    CHECK(here.function[0] != '\0');
}

TEST_CASE("a panic with no hook installed still halts")
{
    ChildRun const outcome{run_child(nullptr, panic_from_named_function)};

    REQUIRE(outcome.spawned);
    CHECK(outcome.halted);
    CHECK_FALSE(outcome.record_received);
}

TEST_CASE("the installed hook reports the message and the call site")
{
    ChildRun const outcome{
        run_child(recording_hook, panic_from_named_function)};

    REQUIRE(outcome.spawned);
    CHECK(outcome.halted);
    REQUIRE(outcome.record_received);
    CHECK(equals(outcome.record.message.data(), outcome.record.message_size,
                 "named panic"));
    CHECK(ends_with(outcome.record.file.data(), outcome.record.file_size,
                    "test_panic.cpp"));
    CHECK(equals(outcome.record.function.data(), outcome.record.function_size,
                 "panic_from_named_function"));
    CHECK(outcome.record.line == NAMED_PANIC_LINE);
}

TEST_CASE("clearing the hook stops reporting but not the halt")
{
    ChildRun const outcome{
        run_child(recording_hook, panic_after_clearing_hook)};

    REQUIRE(outcome.spawned);
    CHECK(outcome.halted);
    CHECK_FALSE(outcome.record_received);
}

TEST_CASE("a located contract violation routes through panic")
{
    ChildRun const outcome{
        run_child(recording_hook, violate_contract_with_location)};

    REQUIRE(outcome.spawned);
    CHECK(outcome.halted);
    REQUIRE(outcome.record_received);
    CHECK(equals(outcome.record.message.data(), outcome.record.message_size,
                 "contract violation"));
    CHECK(ends_with(outcome.record.file.data(), outcome.record.file_size,
                    "test_panic.cpp"));
    CHECK(equals(outcome.record.function.data(), outcome.record.function_size,
                 "violate_contract_with_location"));
    CHECK(outcome.record.line == CONTRACT_LINE);
}

TEST_CASE("the no-argument contract violation still traps")
{
    CHECK(dreadstd_test::dies_by_signal([] -> void { contract_violation(); }));
}
