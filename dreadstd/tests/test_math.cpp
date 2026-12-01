// Tests for dreadstd::core::math -- min/max, div_ceil, gcd, isqrt and Q1616
// fixed point.
//
// The compile-time half is the specification: every boundary in the header's
// contract is a `static_assert`, including the one-value-past cases that make
// `div_ceil` and `isqrt` easy to get wrong by one. No case uses floating point,
// because the header must not either.
//
// The run-time cases repeat the boundary checks on values that were not
// literals, and verify `isqrt` by the defining inequality rather than by a
// table.

#include <dreadstd/core/math.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/widths.hpp>

#include <doctest/doctest.h>

using dreadstd::core::div_ceil;
using dreadstd::core::gcd;
using dreadstd::core::isqrt;
using dreadstd::core::max;
using dreadstd::core::min;
using dreadstd::core::Q1616;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreadstd::core::usize;

namespace
{
using dreadstd::core::i32;

constexpr i32 I32_MAX{0x7FFFFFFF};
constexpr i32 I32_MIN{-I32_MAX - 1};
constexpr u32 U32_MAX{0xFFFFFFFFu};
constexpr u64 U64_MAX{0xFFFFFFFFFFFFFFFFull};
}  // namespace

// ---------------------------------------------------------------------------
// min / max: pure selection, exact at every extreme, integers only
// ---------------------------------------------------------------------------

static_assert(min(5, 5) == 5, "a tie returns the first argument");
static_assert(max(5, 5) == 5, "a tie returns the first argument");

static_assert(min(-3, 4) == -3);
static_assert(min(4, -3) == -3);
static_assert(max(-3, 4) == 4);
static_assert(max(4, -3) == 4);

static_assert(min(I32_MIN, I32_MAX) == I32_MIN,
              "the signed extremes select exactly");
static_assert(max(I32_MIN, I32_MAX) == I32_MAX);
static_assert(min(I32_MAX, I32_MIN) == I32_MIN);
static_assert(max(I32_MAX, I32_MIN) == I32_MAX);

static_assert(min(-1'000'000, 1'000'000) == -1'000'000,
              "magnitude does not matter, the sign does");
static_assert(max(-1'000'000, 1'000'000) == 1'000'000);

static_assert(min(u32{0}, U32_MAX) == u32{0},
              "the unsigned extremes select without wrapping");
static_assert(max(u32{0}, U32_MAX) == U32_MAX);
static_assert(min(U32_MAX, u32{0}) == u32{0});
static_assert(max(U32_MAX, u32{0}) == U32_MAX);

static_assert(min(u64{0}, U64_MAX) == u64{0});
static_assert(max(u64{0}, U64_MAX) == U64_MAX);

// Deduction refuses mixed types and non-`Integer` types.
template<typename A, typename B>
concept MinCallable = requires(A a, B b) { min(a, b); };

template<typename A, typename B>
concept MaxCallable = requires(A a, B b) { max(a, b); };

static_assert(MinCallable<i32, i32>, "matching integer types are accepted");
static_assert(MaxCallable<i32, i32>);
static_assert(!MinCallable<i32, u32>, "mixed signedness fails deduction");
static_assert(!MaxCallable<i32, u32>);
static_assert(!MinCallable<bool, bool>, "bool is not an Integer");
static_assert(!MaxCallable<bool, bool>);
static_assert(!MinCallable<char, char>, "the character types are not Integer");
static_assert(!MaxCallable<char, char>);

// ---------------------------------------------------------------------------
// div_ceil: a nonzero remainder rounds the quotient up, never `a + b - 1`
// ---------------------------------------------------------------------------

static_assert(div_ceil<usize>(0, 7) == 0, "zero divides to zero");
static_assert(div_ceil<usize>(1, 7) == 1, "any remainder rounds up");
static_assert(div_ceil<usize>(6, 7) == 1);
static_assert(div_ceil<usize>(7, 7) == 1, "an exact division does not add one");
static_assert(div_ceil<usize>(8, 7) == 2);
static_assert(div_ceil<usize>(14, 7) == 2);
static_assert(div_ceil<usize>(15, 7) == 3);
static_assert(div_ceil<usize>(1, 1) == 1);

// The case `(a + b - 1) / b` gets wrong: the addition would wrap.
static_assert(div_ceil<u64>(U64_MAX, 2) == 0x8000000000000000ull,
              "the largest dividend rounds up without overflowing");
static_assert(div_ceil<u32>(0xFFFFFFFFu, 2u) == 0x80000000u);

// A narrow type, where the division promotes to int and the cast back is
// required rather than cosmetic.
static_assert(div_ceil<u8>(u8{255}, u8{2}) == u8{128});
static_assert(div_ceil<u8>(u8{255}, u8{1}) == u8{255});

// ---------------------------------------------------------------------------
// gcd: Euclid, with gcd(0, 0) as the identity
// ---------------------------------------------------------------------------

static_assert(gcd<usize>(0, 0) == 0, "the identity");
static_assert(gcd<usize>(0, 5) == 5);
static_assert(gcd<usize>(5, 0) == 5);
static_assert(gcd<usize>(12, 18) == 6);
static_assert(gcd<usize>(18, 12) == 6, "symmetric");
static_assert(gcd<usize>(17, 5) == 1, "coprime");
static_assert(gcd<usize>(7, 7) == 7);
static_assert(gcd<u64>(U64_MAX, U64_MAX - 1) == 1,
              "consecutive values are coprime, whatever the type width");

// ---------------------------------------------------------------------------
// isqrt: the floor of the exact root
// ---------------------------------------------------------------------------

static_assert(isqrt<usize>(0) == 0);
static_assert(isqrt<usize>(1) == 1);
static_assert(isqrt<usize>(2) == 1, "the floor, not the ceiling");
static_assert(isqrt<usize>(3) == 1);
static_assert(isqrt<usize>(4) == 2);
static_assert(isqrt<usize>(8) == 2);
static_assert(isqrt<usize>(9) == 3);
static_assert(isqrt<usize>(15) == 3);
static_assert(isqrt<usize>(16) == 4);
static_assert(isqrt<usize>(17) == 4);
static_assert(isqrt<usize>(1'000'000) == 1000);
static_assert(isqrt<usize>(1'000'001) == 1000);

static_assert(isqrt<u64>(U64_MAX) == 0xFFFFFFFFull,
              "the largest u64 has the largest u32 as its floor root");
static_assert(isqrt<u64>(1ull << 62u) == 1ull << 31u, "an exact power of four");
static_assert(isqrt<u32>(0xFFFFFFFFu) == 0xFFFFu);

// ---------------------------------------------------------------------------
// Q1616 construction and the raw representation
// ---------------------------------------------------------------------------

static_assert(Q1616::k_fraction_bits == 16);
static_assert(Q1616::k_one == 65'536);
static_assert(Q1616{}.raw() == 0, "default construction is zero");
static_assert(Q1616::from_raw(0).raw() == 0);
static_assert(Q1616::from_raw(-1).raw() == -1, "from_raw is exact");

static_assert(Q1616::from_int(1).value().raw() == 65'536);
static_assert(Q1616::from_int(-1).value().raw() == -65'536);
static_assert(Q1616::from_int(0).value().raw() == 0);
static_assert(Q1616::from_int(32'767).value().raw() == 32'767 * 65'536,
              "the largest whole value");
static_assert(Q1616::from_int(-32'768).value().raw() == I32_MIN,
              "the smallest");
static_assert(Q1616::from_int(32'768).has_value() == false, "one past the top");
static_assert(Q1616::from_int(-32'769).has_value() == false,
              "one past the bottom");

static_assert(Q1616::from_raw(65'536).whole() == 1);
static_assert(Q1616::from_raw(-65'536).whole() == -1);
static_assert(Q1616::from_raw(16'384).whole() == 0,
              "the fractional part is not whole");
static_assert(Q1616::from_raw(16'384).fraction() == 16'384);
static_assert(Q1616::from_raw(-1).whole() == 0, "whole truncates toward zero");
static_assert(Q1616::from_raw(-1).fraction() == -1,
              "the fraction keeps the sign");
static_assert(Q1616::from_raw(-65'537).whole() == -1);
static_assert(Q1616::from_raw(-65'537).fraction() == -1);

// ---------------------------------------------------------------------------
// Q1616 arithmetic: exact where it can be, a Result where it cannot
// ---------------------------------------------------------------------------

static_assert(Q1616::from_int(2)
                  .value()
                  .checked_add(Q1616::from_int(3).value())
                  .value()
                  .raw() == 5 * 65'536);
static_assert(Q1616::from_int(2)
                  .value()
                  .checked_sub(Q1616::from_int(3).value())
                  .value()
                  .raw() == -65'536);
static_assert(
    Q1616::from_raw(I32_MAX).checked_add(Q1616::from_raw(1)).has_value() ==
        false,
    "addition reports overflow");
static_assert(
    Q1616::from_raw(I32_MIN).checked_sub(Q1616::from_raw(1)).has_value() ==
        false,
    "subtraction too");

static_assert(Q1616::from_int(2)
                      .value()
                      .checked_mul(Q1616::from_int(3).value())
                      .value()
                      .raw() == 6 * 65'536,
              "2 * 3 = 6");
static_assert(Q1616::from_raw(98'304)
                      .checked_mul(Q1616::from_raw(163'840))
                      .value()
                      .raw() == 245'760,
              "1.5 * 2.5 = 3.75");
static_assert(
    Q1616::from_raw(1).checked_mul(Q1616::from_raw(1)).value().raw() == 0,
    "a product below one step truncates to zero");
static_assert(Q1616::from_raw(-98'304)
                      .checked_mul(Q1616::from_raw(163'840))
                      .value()
                      .raw() == -245'760,
              "the sign is carried");
static_assert(Q1616::from_raw(I32_MAX)
                      .checked_mul(Q1616::from_raw(I32_MAX))
                      .has_value() == false,
              "a product with no room in i32 reports it");

static_assert(Q1616::from_int(1)
                      .value()
                      .checked_div(Q1616::from_int(2).value())
                      .value()
                      .raw() == 32'768,
              "1 / 2 = 0.5");
static_assert(Q1616::from_raw(32'768)
                      .checked_div(Q1616::from_raw(16'384))
                      .value()
                      .raw() == 131'072,
              "0.5 / 0.25 = 2");
static_assert(
    Q1616::from_raw(1).checked_div(Q1616::from_int(2).value()).value().raw() ==
        0,
    "a quotient below one step truncates to zero");
static_assert(
    Q1616::from_raw(I32_MAX).checked_div(Q1616::from_raw(1)).has_value() ==
        false,
    "a quotient with no room in i32 reports it");

// ---------------------------------------------------------------------------
// Q1616 comparisons
// ---------------------------------------------------------------------------

static_assert(Q1616::from_int(1).value() == Q1616::from_raw(65'536));
static_assert(Q1616::from_int(1).value() != Q1616::from_int(2).value());
static_assert(Q1616::from_int(1).value() < Q1616::from_int(2).value());
static_assert(Q1616::from_int(1).value() <= Q1616::from_int(1).value());
static_assert(Q1616::from_int(2).value() > Q1616::from_int(1).value());
static_assert(Q1616::from_int(2).value() >= Q1616::from_int(2).value());
static_assert(Q1616::from_int(-1).value() < Q1616::from_int(0).value());

// ---------------------------------------------------------------------------
// The run-time half
// ---------------------------------------------------------------------------

TEST_CASE("min and max agree with the boundary table on run-time values")
{
    i32 const low{I32_MIN};
    i32 const high{I32_MAX};

    CHECK(min(low, high) == low);
    CHECK(max(low, high) == high);
    CHECK(min(high, low) == low);
    CHECK(max(high, low) == high);

    u64 const top{U64_MAX};
    CHECK(min(u64{0}, top) == u64{0});
    CHECK(max(u64{0}, top) == top);

    i32 const minus{-7};
    i32 const plus{7};
    CHECK(min(minus, plus) == minus);
    CHECK(max(minus, plus) == plus);
}

TEST_CASE("isqrt satisfies its defining inequality")
{
    for (usize value{0}; value < 1000; ++value)
    {
        usize const root{isqrt(value)};
        CHECK(root * root <= value);
        CHECK((root + 1) * (root + 1) > value);
    }
}

TEST_CASE("div_ceil and gcd agree with the boundary table on run-time values")
{
    usize const dividend{1001};

    CHECK(div_ceil<usize>(dividend, 10) == 101);
    CHECK(div_ceil<usize>(dividend + 9, 10) == 101);
    CHECK(gcd<usize>(dividend, 10) == 1);
    CHECK(gcd<usize>(462, 1071) == 21);
}

TEST_CASE("fixed-point arithmetic on a run-time value")
{
    using dreadstd::core::ArithmeticError;
    auto const half{
        Q1616::from_int(1).value().checked_div(Q1616::from_int(2).value())};
    REQUIRE(half.has_value());

    auto const quarter{half.value().checked_mul(half.value())};
    REQUIRE(quarter.has_value());
    CHECK(quarter.value().raw() == 16'384);

    auto const overflowed{
        Q1616::from_raw(I32_MAX).checked_add(Q1616::from_raw(1))};
    CHECK_FALSE(overflowed.has_value());
    CHECK(overflowed.error() == ArithmeticError::Overflow);
}
