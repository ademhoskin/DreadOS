// Tests for dreadstd::core::NonZero -- an integer that is never zero.
//
// The layout and triviality claims are `static_assert`s, because they are what
// makes the type usable as a `Result` payload. The zero constructor traps, and
// "the process does not survive" can only be observed from outside, so that one
// test forks.

#include <dreadstd/core/nonzero.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/widths.hpp>

#include <cstdlib>
#include <type_traits>

#include "death.hpp"
#include <doctest/doctest.h>

using dreadstd::core::checked_nonzero;
using dreadstd::core::NonZero;
using dreadstd::core::NonZeroError;
using dreadstd::core::Result;
using dreadstd::core::u32;
using dreadstd::core::u8;

// ---------------------------------------------------------------------------
// Layout and storage properties
// ---------------------------------------------------------------------------

static_assert(sizeof(NonZero<u32>) == sizeof(u32),
              "the invariant costs no bytes");
static_assert(sizeof(NonZero<u8>) == sizeof(u8),
              "no padding for narrow widths");
static_assert(std::is_trivially_copyable_v<NonZero<u32>>,
              "memcpy-able, like the type it wraps");
static_assert(std::is_trivially_destructible_v<NonZero<u32>>,
              "no destructor work");
static_assert(std::is_default_constructible_v<NonZero<u32>>,
              "default constructible, so Result can hold it");

// The constructor is explicit: an implicit u32 -> NonZero conversion would let
// a zero slip in wherever the parameter type happens to be NonZero.
static_assert(std::is_constructible_v<NonZero<u32>, u32>,
              "explicit construction is allowed");
static_assert(!std::is_convertible_v<u32, NonZero<u32>>, "but not implicitly");

// ---------------------------------------------------------------------------
// Default construction is 1, the smallest legal value
// ---------------------------------------------------------------------------

static_assert(NonZero<u32>::k_default_value == 1,
              "the default member constant is 1");
static_assert(NonZero<u32>{}.get() == 1,
              "a default-constructed NonZero holds 1");
static_assert(NonZero<u8>{}.get() == 1, "and so does a narrow one");

// ---------------------------------------------------------------------------
// Construction and checked_nonzero
// ---------------------------------------------------------------------------

static_assert(NonZero<u32>{7}.get() == 7, "construction stores the value");
static_assert(NonZero<u32>{1}.get() == 1, "1 is legal");
static_assert(NonZero<u32>{0xFFFFFFFFu}.get() == 0xFFFFFFFFu,
              "so is the maximum");

constexpr auto held{checked_nonzero(9)};
static_assert(held.has_value(), "checked_nonzero accepts a nonzero value");
static_assert(held.value().get() == 9, "checked_nonzero stores it");

constexpr auto refused{checked_nonzero(0)};
static_assert(!refused.has_value(), "checked_nonzero refuses zero");
static_assert(refused.error() == NonZeroError::Zero, "and says why");

// A Result whose payload is NonZero: this is the reason the default exists.
constexpr auto as_payload{checked_nonzero(u8{0})};
static_assert(!as_payload.has_value(),
              "Result<NonZero<u8>, NonZeroError> instantiates");
static_assert(std::is_same_v<std::remove_cv_t<decltype(as_payload)>,
                             Result<NonZero<u8>, NonZeroError>>,
              "the payload type is a plain Result of the NonZero");

// ---------------------------------------------------------------------------
// Comparison
// ---------------------------------------------------------------------------

static_assert(NonZero<u32>{3} == NonZero<u32>{3}, "equal values compare equal");
static_assert(NonZero<u32>{3} != NonZero<u32>{4},
              "different values compare unequal");
static_assert(NonZero<u32>{} == NonZero<u32>{1}, "the default equals 1");

// ---------------------------------------------------------------------------
// Runtime: the zero trap
// ---------------------------------------------------------------------------

TEST_CASE("constructing a NonZero from zero traps")
{
    CHECK(dreadstd_test::dies_by_signal([]() -> void
                                        { NonZero<u32> bad{u32{0}}; }));
}

TEST_CASE("checked_nonzero returns the error arm instead of trapping")
{
    auto const result{checked_nonzero(0)};
    CHECK_FALSE(result.has_value());
    CHECK(result.error() == NonZeroError::Zero);
}
