// Tests for dreadstd::core::Unit -- the empty success type.
//
// The type itself is four lines; what matters is the handful of properties
// generic code relies on. `Result<Unit, E>` is exercised in test_result.cpp.

#include <dreadstd/core/unit.hpp>

#include <type_traits>

#include <doctest/doctest.h>

using dreadstd::core::Unit;

static_assert(sizeof(Unit) == 1, "an empty success value costs one byte");
static_assert(alignof(Unit) == 1, "no alignment requirement");
static_assert(std::is_trivially_copyable_v<Unit>,
              "a Unit must stay memcpy-able");
static_assert(std::is_trivially_destructible_v<Unit>, "no destructor work");
static_assert(std::is_default_constructible_v<Unit>,
              "generic code default-constructs it");

TEST_CASE("every Unit equals every other")
{
    constexpr Unit a{};
    constexpr Unit b{};
    static_assert(a == b);
    static_assert(!(a != b));
    CHECK(a == b);
}
