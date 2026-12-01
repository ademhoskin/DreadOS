// The live half of DREADSTD_DEBUG_ASSERT (T2.03): with no NDEBUG, the check
// exists, it evaluates its argument exactly once, and a false argument kills
// the process.
//
// NDEBUG IS UNDEFINED HERE, BEFORE THE FIRST INCLUDE. The suite is built
// Release, which defines it, so without this the macro under test would expand
// to
// `((void)0)` and every case below would pass for the wrong reason -- a check
// that never existed looks exactly like one that held. This works because the
// macro is per-translation-unit, which is also why the pattern is confined to
// tests: a library header that read NDEBUG differently in two TUs would be an
// ODR defect.
//
// The opposite half is tests/test_debug_assert_release.cpp.
#undef NDEBUG

#include <dreadstd/core/contract.hpp>

#include "death.hpp"
#include <doctest/doctest.h>

TEST_CASE("a true debug assert is silent")
{
    DREADSTD_DEBUG_ASSERT(1 + 1 == 2);
    CHECK(true);
}

TEST_CASE("a false debug assert TRAPS")
{
    CHECK(dreadstd_test::dies_by_signal([]() -> void
                                        { DREADSTD_DEBUG_ASSERT(false); }));
}

TEST_CASE("the argument is evaluated in a debug build, exactly once")
{
    int evaluations{0};
    DREADSTD_DEBUG_ASSERT(++evaluations == 1);
    CHECK(evaluations == 1);
}

TEST_CASE("a runtime condition is what traps, not just a literal")
{
    // A `false` literal can be diagnosed at compile time, so the trap is also
    // reached through a value the compiler cannot fold into a constant.
    int value{0};
    CHECK(dreadstd_test::dies_by_signal(
        [value]() -> void { DREADSTD_DEBUG_ASSERT(value != 0); }));
}

TEST_CASE("the expansion is a statement, so it needs no braces")
{
    // The whole expansion is one parenthesised expression statement, which is
    // what lets it be used where a statement goes without a `do { } while (0)`
    // wrapper.
    bool checked{false};
    if (true)
    {
        DREADSTD_DEBUG_ASSERT(true);
        checked = true;
    }
    CHECK(checked);
}
