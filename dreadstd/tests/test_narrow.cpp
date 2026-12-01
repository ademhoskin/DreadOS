// Tests for dreadstd::core::narrow -- checked and unchecked integer
// conversions.
//
// The checked form is compared against `std::in_range`, which is the standard
// library's own answer to the same question and shares no code with this
// header: a correlated bug is the one thing a reference has to rule out.
//
// Exhaustive over 8-bit sources at compile time, over 16-bit sources at run
// time, and over boundary values for 32- and 64-bit types.

#include <dreadstd/core/narrow.hpp>
#include <dreadstd/core/widths.hpp>

#include <cstdint>
#include <limits>
#include <type_traits>
#include <utility>

#include <doctest/doctest.h>

using dreadstd::core::i16;
using dreadstd::core::i32;
using dreadstd::core::i64;
using dreadstd::core::i8;
using dreadstd::core::narrow;
using dreadstd::core::narrow_cast;
using dreadstd::core::NarrowError;
using dreadstd::core::u16;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;

namespace
{
/// Every value of an 8-bit unsigned source, against the standard's oracle.
template<typename To> constexpr auto narrow_matches_u8() -> bool
{
    for (unsigned v{0}; v < 256; ++v)
    {
        auto const from{static_cast<u8>(v)};
        if (narrow<To>(from).has_value() != std::in_range<To>(from))
        {
            return false;
        }
    }
    return true;
}

/// Every value of an 8-bit signed source.
template<typename To> constexpr auto narrow_matches_i8() -> bool
{
    for (int v{-128}; v < 128; ++v)
    {
        auto const from{static_cast<i8>(v)};
        if (narrow<To>(from).has_value() != std::in_range<To>(from))
        {
            return false;
        }
    }
    return true;
}
}  // namespace

// ---------------------------------------------------------------------------
// Exhaustive over 8-bit sources
// ---------------------------------------------------------------------------

static_assert(narrow_matches_u8<u8>(), "u8 -> u8");
static_assert(narrow_matches_u8<i8>(), "u8 -> i8");
static_assert(narrow_matches_u8<u16>(), "u8 -> u16");
static_assert(narrow_matches_u8<i16>(), "u8 -> i16");
static_assert(narrow_matches_u8<u32>(), "u8 -> u32");
static_assert(narrow_matches_u8<i32>(), "u8 -> i32");

static_assert(narrow_matches_i8<u8>(), "i8 -> u8");
static_assert(narrow_matches_i8<i8>(), "i8 -> i8");
static_assert(narrow_matches_i8<u16>(), "i8 -> u16");
static_assert(narrow_matches_i8<i16>(), "i8 -> i16");
static_assert(narrow_matches_i8<u32>(), "i8 -> u32");
static_assert(narrow_matches_i8<i32>(), "i8 -> i32");

// ---------------------------------------------------------------------------
// Boundaries, written out rather than derived
// ---------------------------------------------------------------------------

static_assert(narrow<u8>(u16{0}).value() == 0, "zero converts");
static_assert(narrow<u8>(u16{255}).has_value(),
              "the maximum of the destination converts");
static_assert(!narrow<u8>(u16{256}).has_value(), "one past it does not");
static_assert(narrow<u8>(u16{256}).error() == NarrowError::OutOfRange,
              "and reports OutOfRange");

static_assert(narrow<i8>(i16{-128}).has_value(),
              "the minimum of the destination converts");
static_assert(!narrow<i8>(i16{-129}).has_value(), "one below it does not");
static_assert(narrow<i8>(i16{127}).has_value(), "the maximum converts");
static_assert(!narrow<i8>(i16{128}).has_value(), "one above it does not");

// Signed to unsigned: negatives fail, everything else is a range question.
static_assert(!narrow<u8>(i16{-1}).has_value(),
              "a negative cannot become unsigned");
static_assert(narrow<u8>(i16{0}).value() == 0,
              "zero is the boundary that works");
static_assert(narrow<u8>(i16{255}).has_value(), "255 fits");
static_assert(!narrow<u8>(i16{256}).has_value(), "256 does not");

// Unsigned to signed: the top half fails.
static_assert(narrow<i8>(u8{127}).has_value(), "127 fits an i8");
static_assert(!narrow<i8>(u8{128}).has_value(), "128 does not");
static_assert(!narrow<i8>(u8{255}).has_value(), "255 does not");

// Widening is always exact.
static_assert(narrow<u64>(u8{255}).value() == 255, "widening unsigned");
static_assert(narrow<i64>(i8{-128}).value() == -128,
              "widening signed keeps the sign");
static_assert(narrow<u64>(u32{0xFFFFFFFFu}).value() == 0xFFFFFFFFu,
              "u32 -> u64");
static_assert(narrow<i64>(u32{0xFFFFFFFFu}).value() == 0xFFFFFFFF,
              "u32 -> i64");

// The 64-bit boundaries, where a wrong intermediate width shows up.
static_assert(narrow<i64>(u64{0x7FFFFFFFFFFFFFFFull}).has_value(),
              "i64 max fits");
static_assert(!narrow<i64>(u64{0x8000000000000000ull}).has_value(),
              "i64 max + 1 does not");
static_assert(!narrow<u64>(i64{-1}).has_value(), "negative into u64 fails");
static_assert(narrow<u64>(i64{0}).has_value(), "zero into u64 works");
static_assert(!narrow<u32>(u64{0x100000000ull}).has_value(),
              "u64 -> u32 refuses 2^32");
static_assert(narrow<u32>(u64{0xFFFFFFFFull}).has_value(),
              "and accepts 2^32 - 1");
static_assert(!narrow<i32>(i64{0x80000000ll}).has_value(),
              "i64 -> i32 refuses 2^31");
static_assert(narrow<i32>(i64{-0x80000000ll}).has_value(), "and accepts -2^31");

// Equality of types is the identity and cannot fail.
static_assert(narrow<u32>(u32{7}).value() == 7, "same type converts");
static_assert(narrow<i64>(i64{-9}).value() == -9, "same type, signed");

// The result type is the destination, not the source.
static_assert(
    std::is_same_v<std::remove_cvref_t<decltype(narrow<u16>(u8{1}).value())>,
                   u16>,
    "narrow returns To");
static_assert(std::is_same_v<decltype(narrow_cast<u8>(u32{1})), u8>,
              "narrow_cast returns To");

// ---------------------------------------------------------------------------
// narrow_cast: truncation, on purpose
// ---------------------------------------------------------------------------

static_assert(narrow_cast<u8>(u16{0x0102}) == 0x02,
              "truncates to the low byte");
static_assert(narrow_cast<u16>(u32{0xFFFFFFFFu}) == 0xFFFF,
              "truncates to the low word");
static_assert(narrow_cast<i8>(u8{200}) == -56,
              "reinterprets the top half as negative");
static_assert(narrow_cast<u8>(i8{-56}) == 200, "and back again");
static_assert(narrow_cast<u8>(u8{9}) == 9,
              "is the identity when the types match");
static_assert(narrow_cast<u64>(u32{7}) == 7,
              "widening is exact, as static_cast is");

// ---------------------------------------------------------------------------
// Runtime: 16-bit sources exhaustively, plus the property in the task's proof
// column: the checked form never truncates a value it accepts.
// ---------------------------------------------------------------------------

TEST_CASE("narrow matches std::in_range over every 16-bit source value")
{
    for (u32 v{0}; v <= 0xFFFFu; ++v)
    {
        auto const from{static_cast<u16>(v)};
        CHECK(narrow<u8>(from).has_value() == std::in_range<u8>(from));
        CHECK(narrow<i8>(from).has_value() == std::in_range<i8>(from));
        CHECK(narrow<i16>(from).has_value() == std::in_range<i16>(from));
        CHECK(narrow<u32>(from).has_value() == std::in_range<u32>(from));
    }

    for (i32 v{-32'768}; v <= 32'767; ++v)
    {
        auto const from{static_cast<i16>(v)};
        CHECK(narrow<u8>(from).has_value() == std::in_range<u8>(from));
        CHECK(narrow<i8>(from).has_value() == std::in_range<i8>(from));
        CHECK(narrow<u16>(from).has_value() == std::in_range<u16>(from));
    }
}

TEST_CASE("a value the checked form accepts always survives the round trip")
{
    for (u32 v{0}; v <= 0xFFFFu; ++v)
    {
        auto const from{static_cast<u16>(v)};
        auto const to{narrow<u8>(from)};
        if (to.has_value())
        {
            REQUIRE(static_cast<u16>(to.value()) == from);
        }
    }

    for (i32 v{-32'768}; v <= 32'767; ++v)
    {
        auto const from{static_cast<i16>(v)};
        auto const to{narrow<i8>(from)};
        if (to.has_value())
        {
            REQUIRE(static_cast<i16>(to.value()) == from);
        }
    }
}
