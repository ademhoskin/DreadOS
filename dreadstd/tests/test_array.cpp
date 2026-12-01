// Tests for dreadstd::core::array -- the fixed-extent aggregate (T7.02).
//
// Two halves. The compile-time half is `static_assert`: the type is an
// aggregate, its size is the raw array's, and the accessors work in a constant
// expression -- a template that lost those properties would fail to build
// rather than quietly becoming a runtime cost. The runtime half covers element
// lifetime (each element constructed once and destroyed once) and the one
// trapping case, `at()` with an index past the end, which kills the process and
// is therefore observed from outside with the shared fork helper.
//
// The trap test runs in whatever configuration the suite is built with, which
// is Release with NDEBUG defined. `at()` therefore traps with NDEBUG set, not
// only in a debug build; if the check became conditional on NDEBUG again, this
// test would fail rather than pass vacuously.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/widths.hpp>

#include <type_traits>

#include "death.hpp"
#include <doctest/doctest.h>

using dreadstd::core::Array;
using dreadstd::core::u32;
using dreadstd::core::usize;

namespace
{
using dreadstd::core::u64;
using dreadstd::core::u8;

constexpr Array<u32, 3> THREE{
    .values = {1, 2, 3}
};

// `constinit`, not `constexpr`: the property here is that the aggregate needs
// no runtime initializer, which is exactly what a user-declared constructor
// would have taken away. A `constinit` variable is not readable in a constant
// expression, so its values are checked at run time instead.
constinit Array<u32, 4> const CONSTINIT_NUMBERS{
    .values = {10, 20, 30, 40}
};

// --- an aggregate, and it stays one ----------------------------------------
static_assert(
    std::is_aggregate_v<Array<u32, 3>>,
    "no user-declared constructor: brace init, constinit and static_assert");
static_assert(std::is_trivially_copyable_v<Array<u32, 3>>,
              "and nothing to copy but the elements");
static_assert(std::is_standard_layout_v<Array<u64, 2>>,
              "the elements come first and only");

// --- the elements, and nothing else ---------------------------------------
static_assert(sizeof(Array<u32, 3>) == 3 * sizeof(u32),
              "an array is exactly its elements: there is nowhere for a heap "
              "handle to hide");
static_assert(sizeof(Array<u8, 1>) == sizeof(u8),
              "a one-element array adds no bytes");
static_assert(alignof(Array<u64, 2>) == alignof(u64), "and no alignment");

// --- the accessors are constant expressions -------------------------------
constexpr auto sum_with_range_for() -> u32
{
    u32 total{0};
    for (u32 value : THREE)
    {
        total += value;
    }
    return total;
}
static_assert(sum_with_range_for() == 6,
              "range-for over an array works in a constant expression");

constexpr auto accessors_work() -> bool
{
    Array<u32, 2> numbers{
        .values = {1, 2}
    };
    numbers[0]           = 7;
    numbers.at(usize{1}) = 8;
    return numbers.front() == 7 &&
           numbers.back() == 8 &&
           numbers.size() == 2 &&
           numbers.data() == &numbers[0];
}
static_assert(accessors_work(),
              "operator[], at, front, back, size and data are constexpr");
static_assert(THREE.front() == 1 && THREE.back() == 3,
              "the const overloads of front and back are constexpr");
static_assert(THREE.end() - THREE.begin() == 3,
              "const begin/end span exactly N elements");
static_assert(THREE.data() == THREE.begin(),
              "data and begin name the same element");

// --- exactly N live elements ----------------------------------------------
/// Counts constructions and destructions, so "each element exactly once" is
/// observed rather than argued.
struct Counted
{
    Counted() noexcept
    {
        ++constructions;
    }
    Counted(Counted const&) noexcept
    {
        ++constructions;
    }
    ~Counted() noexcept
    {
        ++destructions;
    }

    static inline int constructions{0};
    static inline int destructions{0};
};

/// Not default constructible: an aggregate must still take it, because the
/// elements are the caller's braces and not a constructor's default.
struct NoDefault
{
    u32 id;
};
}  // namespace

TEST_CASE("every element is constructed once and destroyed once")
{
    Counted::constructions = 0;
    Counted::destructions  = 0;
    {
        Array<Counted, 3> counted{};
        CHECK(counted.size() == 3);
        CHECK(Counted::constructions == 3);
        CHECK(Counted::destructions == 0);
    }
    CHECK(Counted::constructions == 3);
    CHECK(Counted::destructions == 3);
}

TEST_CASE("an element type need not be default constructible")
{
    Array<NoDefault, 2> nodes{
        .values = {NoDefault{.id = 1}, NoDefault{.id = 2}}
    };
    CHECK(nodes.front().id == 1);
    CHECK(nodes.back().id == 2);
}

TEST_CASE("the const overloads read a const array")
{
    Array<u32, 3> const three{
        .values = {1, 2, 3}
    };
    CHECK(three.size() == 3);
    CHECK(three.at(usize{0}) == 1);
    CHECK(three.front() == 1);
    CHECK(three.back() == 3);
    CHECK(three.data() == three.begin());
    CHECK(three.end() == three.begin() + 3);
}

TEST_CASE("a constinit array is constant-initialised and reads its elements")
{
    CHECK(CONSTINIT_NUMBERS.size() == 4);
    CHECK(CONSTINIT_NUMBERS.front() == 10);
    CHECK(CONSTINIT_NUMBERS.back() == 40);
    CHECK(CONSTINIT_NUMBERS.end() - CONSTINIT_NUMBERS.begin() == 4);
}

TEST_CASE("a one-element array has the same front and back")
{
    Array<u32, 1> single{.values = {9}};
    CHECK(single.front() == 9);
    CHECK(single.back() == 9);
    CHECK(single.size() == 1);
}

TEST_CASE("at() past the end TRAPS")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<u32, 3> three{
                .values = {1, 2, 3}
            };
            (void)three.at(usize{3});
        }));
}

TEST_CASE("at() on the last element is in range")
{
    // The exact boundary must NOT trap: an off-by-one check that rejects the
    // last live element is as wrong as one that accepts one past it.
    CHECK_FALSE(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<u32, 3> three{
                .values = {1, 2, 3}
            };
            (void)three.at(usize{2});
        }));
    CHECK(THREE.at(usize{2}) == 3);
}
