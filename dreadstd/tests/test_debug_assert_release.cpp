// The compiled-out half of DREADSTD_DEBUG_ASSERT (T2.03).
//
// This TU is built the way the suite is built -- Release, with NDEBUG defined
// -- so the macro expands to `((void)0)`. Two properties are checked, and
// neither can be checked by a passing expression: the argument is NOT
// evaluated, and the argument need not name anything that exists. The second is
// a compile-time property, so this file failing to build IS the failure; there
// is no assertion for it, only the code below.
//
// The #error is not decoration. Without NDEBUG this TU would silently test the
// live path instead, and the "not evaluated" checks would fail for a reason
// that has nothing to do with the macro. The build configuration is a
// precondition of these tests, so it is stated as one.
//
// NDEBUG is *not* undefined here: the other half of the pair is
// tests/test_debug_assert.cpp.

#ifndef NDEBUG
#error \
    "this translation unit tests the compiled-out path and must be built with NDEBUG"
#endif

#include <dreadstd/core/contract.hpp>

#include <doctest/doctest.h>

namespace
{
/// Bumped by the argument of a compiled-out assert. If the macro evaluated its
/// argument -- or hoisted it into a discarded branch -- this stops being zero.
int evaluations{0};

/// Side-effecting and false: either property alone would hide a bug, so the
/// argument has both.
///
/// `[[maybe_unused]]` is required and is itself the evidence: the macro deletes
/// the only call, so a build without the attribute fails with
/// `-Wunused-function`.
[[maybe_unused]] auto counts_an_evaluation() noexcept -> bool
{
    ++evaluations;
    return false;
}
}  // namespace

TEST_CASE("a compiled-out assert does not evaluate its argument")
{
    evaluations = 0;
    DREADSTD_DEBUG_ASSERT(counts_an_evaluation());
    CHECK(evaluations == 0);
}

TEST_CASE("a compiled-out assert accepts an argument that names nothing")
{
    // `no_such_symbol` is deliberately undeclared. The preprocessor removes the
    // argument before the parser sees it, which is exactly the guarantee a
    // function cannot give: a function's argument has to be a well-formed
    // expression even when the function ignores it.
    DREADSTD_DEBUG_ASSERT(no_such_symbol);
    DREADSTD_DEBUG_ASSERT(no_such_symbol->field[42]);
    CHECK(true);
}

TEST_CASE("a compiled-out assert does not trap on a false expression")
{
    DREADSTD_DEBUG_ASSERT(false);
    CHECK(true);
}
