// Tests for dreadstd::core::contract_violation -- the trap behind every precondition
// check in the library.
//
// These are HOSTED tests: they run on this machine with a normal toolchain.
// The library itself must stay freestanding, which is checked separately. The
// split matters because the interesting failure here is about generated code,
// and you cannot run a kernel to observe it.

// Signal handling OFF, deliberately.
//
// The trap test forks a child that is SUPPOSED to die from SIGILL. fork()
// copies doctest's own signal handler into that child, which then catches the
// trap and prints a "FATAL ERROR: test case CRASHED" block before re-raising.
// The test still passes -- the child does die by signal, which is the property
// being checked -- but the output reads like a failure, and a test suite whose
// success looks like failure is one people learn to ignore.
//
// Turning doctest's POSIX signal handling off lets the child die the ordinary
// way. The cost is losing doctest's stack traces for genuine crashes; the
// benefit is output that means what it says.
#define DOCTEST_CONFIG_NO_POSIX_SIGNALS
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <dreadstd/core/contract.hpp>

#include <cstdlib>

#include <doctest/doctest.h>
#include <sys/wait.h>
#include <unistd.h>

namespace
{
/// A precondition check written the way the library writes them.
auto checked_positive(int v) -> int
{
    using dreadstd::core::contract_violation;
    if (v <= 0)
    {
        contract_violation();
    }
    return v;
}
}  // namespace

TEST_CASE("a satisfied precondition returns normally")
{
    CHECK(checked_positive(7) == 7);
}

TEST_CASE("a violated precondition TRAPS")
{
    // THE regression test. An earlier implementation called std::unreachable()
    // on the failure branch, which is a promise to the optimizer that the
    // branch is never taken -- so it proved the condition always holds and
    // DELETED THE CHECK. At -O2 the function compiled to a passthrough.
    //
    // Forking is the only way to observe this: the property is "the process
    // does not survive", which cannot be asserted in-process.
    //
    // NOTE: only meaningful with optimization ON. Build the tests in release
    // (`just ctest`) -- at -O0 a deleted check and a working one look alike,
    // because the optimizer is what removes it.
    pid_t const pid = fork();
    REQUIRE(pid >= 0);

    if (pid == 0)
    {
        // Child. -1 violates the precondition, so this must not return.
        auto const r = checked_positive(-1);
        // Reached only if the check was optimized away.
        std::_Exit(r);
    }

    int status = 0;
    waitpid(pid, &status, 0);

    // Died from a signal rather than exiting: the trap fired. The specific
    // signal is SIGILL on x86-64 (__builtin_trap emits ud2); asserting only
    // "killed by a signal" keeps this portable and still catches the bug,
    // which manifests as a clean exit.
    CHECK(WIFSIGNALED(status));
}
