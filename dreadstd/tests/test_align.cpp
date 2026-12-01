// Tests for dreadstd::core::align -- power-of-two alignment and bit logarithms.
//
// Written from the slice's agreed signatures before
// include/dreadstd/core/align.hpp existed. A failure here points at a body, not
// at the test.
//
// Almost every case is a `static_assert` rather than a runtime CHECK: the
// surface is `constexpr`, and an implementation that loses constexpr-ness
// should fail to compile instead of quietly becoming a runtime operation. The
// runtime cases exist to check the two things a `static_assert` cannot: the
// reference comparison over a range, and the `checked_align_up` failure path.

#include <dreadstd/core/align.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/widths.hpp>

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include <doctest/doctest.h>

using dreadstd::core::align_down;
using dreadstd::core::align_up;
using dreadstd::core::ArithmeticError;
using dreadstd::core::bit_width;
using dreadstd::core::checked_align_up;
using dreadstd::core::is_aligned;
using dreadstd::core::is_power_of_two;
using dreadstd::core::log2_ceil;
using dreadstd::core::log2_floor;
using dreadstd::core::u16;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreadstd::core::usize;

namespace
{
/// Division-based reference. Deliberately a different shape from the bit tricks
/// the implementation uses, so a wrong mask cannot agree with a wrong mask.
template<usize A, typename T> constexpr auto ref_align_up(T x) -> T
{
    return static_cast<T>(((x + (A - 1)) / A) * A);
}

template<usize A, typename T> constexpr auto ref_align_down(T x) -> T
{
    return static_cast<T>((x / A) * A);
}

/// Largest x for which `align_up<A>(x)` cannot overflow T.
template<typename T, usize A> constexpr auto max_alignable() -> T
{
    return static_cast<T>(static_cast<T>(~T{0}) - static_cast<T>(A - 1));
}

/// Exhaustive per-width check: every x that `align_up<A>` may legally see.
template<typename T, usize A> constexpr auto align_table_holds() -> bool
{
    for (T x{0};; ++x)
    {
        if (align_up<A>(x) != ref_align_up<A>(x))
        {
            return false;
        }
        if (align_down<A>(x) != ref_align_down<A>(x))
        {
            return false;
        }
        if (is_aligned<A>(x) != (ref_align_down<A>(x) == x))
        {
            return false;
        }
        if (x == max_alignable<T, A>())
        {
            return true;
        }
    }
}

/// The logarithms, over every power of two and its neighbours.
template<typename T> constexpr auto log_table_holds() -> bool
{
    constexpr auto bits{static_cast<unsigned>(sizeof(T) * 8)};
    for (unsigned k{0}; k < bits; ++k)
    {
        auto const p{static_cast<T>(T{1} << k)};
        if (log2_floor(p) != static_cast<T>(k) ||
            log2_ceil(p) != static_cast<T>(k) ||
            bit_width(p) != static_cast<T>(k) + T{1})
        {
            return false;
        }
        // k > 0: at k == 0 the neighbour of 1 is 2, which is itself a power of
        // two, so the "strictly between" expectations below do not hold there.
        if (k > 0 && k + 1 < bits)
        {
            auto const next{static_cast<T>(p + 1)};
            if (log2_floor(next) != static_cast<T>(k) ||
                log2_ceil(next) != static_cast<T>(k) + T{1} ||
                bit_width(next) != static_cast<T>(k) + T{1})
            {
                return false;
            }
        }
    }
    auto const max{static_cast<T>(~T{0})};
    return log2_floor(max) == static_cast<T>(bits - 1) &&
           log2_ceil(max) == static_cast<T>(bits) &&
           bit_width(max) == static_cast<T>(bits);
}
}  // namespace

// ---------------------------------------------------------------------------
// is_power_of_two
// ---------------------------------------------------------------------------

static_assert(is_power_of_two(u32{1}), "1 is a power of two");
static_assert(is_power_of_two(u32{2}) &&
                  is_power_of_two(u32{4}) &&
                  is_power_of_two(u32{4096}),
              "powers of two are recognised");
static_assert(is_power_of_two(u64{1} << 63u),
              "the top bit alone is a power of two");
static_assert(!is_power_of_two(u32{0}), "zero is not a power of two");
static_assert(!is_power_of_two(u32{3}) &&
                  !is_power_of_two(u32{6}) &&
                  !is_power_of_two(u32{4095}),
              "non-powers are rejected");
static_assert(!is_power_of_two(static_cast<u64>(~u64{0})),
              "all bits set is not a power of two");

// ---------------------------------------------------------------------------
// align_up / align_down / is_aligned
// ---------------------------------------------------------------------------

static_assert(align_up<16>(u32{0}) == 0, "zero is aligned to anything");
static_assert(align_up<16>(u32{1}) == 16 && align_up<16>(u32{15}) == 16,
              "rounds up to the boundary");
static_assert(align_up<16>(u32{16}) == 16, "an aligned value is unchanged");
static_assert(align_up<16>(u32{17}) == 32, "rounds to the next boundary");

static_assert(align_down<16>(u32{0}) == 0, "zero stays zero");
static_assert(align_down<16>(u32{15}) == 0 && align_down<16>(u32{16}) == 16,
              "rounds down");
static_assert(align_down<16>(u32{17}) == 16, "truncates to the boundary");
static_assert(align_down<16>(u32{4095}) == 4080,
              "truncates near a wide boundary");

static_assert(is_aligned<16>(u32{0}), "zero is aligned");
static_assert(is_aligned<16>(u32{16}) && is_aligned<16>(u32{4096}),
              "multiples are aligned");
static_assert(!is_aligned<16>(u32{15}) && !is_aligned<16>(u32{17}),
              "non-multiples are not");

// A == 1 is the identity, and the template accepts it.
static_assert(align_up<1>(u32{0}) == 0 && align_up<1>(u32{7}) == 7,
              "A == 1 is the identity up");
static_assert(align_down<1>(u32{7}) == 7, "A == 1 is the identity down");
static_assert(is_aligned<1>(u32{7}), "everything is 1-aligned");

// The widest alignment the tests use.
static_assert(align_up<4096>(u32{0}) == 0 && align_up<4096>(u32{1}) == 4096,
              "page alignment rounds up");
static_assert(align_up<4096>(u32{4096}) == 4096 &&
                  align_up<4096>(u32{4097}) == 8192,
              "page alignment holds at the boundary");
static_assert(align_down<4096>(u32{4097}) == 4096,
              "page alignment rounds down");

// Exhaustive over every value a u8 may carry, at every alignment that fits.
static_assert(align_table_holds<u8, 1>(), "u8 exhaustive, A == 1");
static_assert(align_table_holds<u8, 2>(), "u8 exhaustive, A == 2");
static_assert(align_table_holds<u8, 4>(), "u8 exhaustive, A == 4");
static_assert(align_table_holds<u8, 8>(), "u8 exhaustive, A == 8");
static_assert(align_table_holds<u8, 16>(), "u8 exhaustive, A == 16");
static_assert(align_table_holds<u8, 32>(), "u8 exhaustive, A == 32");
static_assert(align_table_holds<u8, 64>(), "u8 exhaustive, A == 64");
static_assert(align_table_holds<u8, 128>(), "u8 exhaustive, A == 128");

// A == 256 is the u8 case the table cannot cover: `A - 1` is 255 and
// `max_alignable<u8, 256>()` is 0, so the loop would assert one value and call
// it exhaustive. The only legal input is 0, so it is asserted on its own.
static_assert(
    align_up<256>(u8{0}) == 0 && align_down<256>(u8{0}) == 0,
    "u8 with A == 256: zero is the only value that may be aligned up");
static_assert(is_aligned<256>(u8{0}), "u8 with A == 256: zero is aligned");

// A mask wider than 32 bits. `A == 2^33` is the first alignment whose mask
// does not fit a `u32`, so a mask that had been truncated to 32 bits agrees
// with every case above and is wrong here -- asserted in the width it is used
// at, not extrapolated from the u32 rows.
static_assert(align_up<0x2'0000'0000>(u64{0x2'0000'0000}) == 0x2'0000'0000,
              "u64 alignment with a 33-bit mask leaves an aligned value alone");
static_assert(
    align_up<0x2'0000'0000>(u64{0x2'0000'0001}) == 0x4'0000'0000,
    "u64 alignment with a 33-bit mask rounds to the next 8 GiB boundary");
static_assert(align_down<0x2'0000'0000>(u64{0x3'2345'6789}) == 0x2'0000'0000,
              "u64 alignment with a 33-bit mask clears everything below it");
static_assert(
    !is_aligned<0x2'0000'0000>(u64{0x1'0000'0000}),
    "u64 alignment with a 33-bit mask sees bit 32, which a u32 mask cannot");

// The widest alignment whose mask still fits a u16, at both ends of the range.
static_assert(align_up<0x8000>(u16{1}) == 0x8000 &&
                  align_up<0x8000>(u16{0x8000}) == 0x8000,
              "u16 with A == 0x8000 rounds up to its top bit");
static_assert(align_down<0x8000>(u16{0xFFFF}) == 0x8000,
              "u16 with A == 0x8000 truncates");
static_assert(
    is_aligned<0x8000>(u16{0x8000}) && !is_aligned<0x8000>(u16{0x7FFF}),
    "u16 with A == 0x8000 distinguishes the top bit from everything below");

// ---------------------------------------------------------------------------
// log2_floor / log2_ceil / bit_width
// ---------------------------------------------------------------------------

static_assert(log2_floor(u32{0}) == 0, "log2_floor(0) is defined as 0");
static_assert(log2_ceil(u32{0}) == 0, "log2_ceil(0) is defined as 0");
static_assert(bit_width(u32{0}) == 0, "zero needs no bits");

static_assert(log2_floor(u32{1}) == 0 &&
                  log2_ceil(u32{1}) == 0 &&
                  bit_width(u32{1}) == 1,
              "one is 2^0");
static_assert(log2_floor(u32{2}) == 1 &&
                  log2_ceil(u32{2}) == 1 &&
                  bit_width(u32{2}) == 2,
              "two is 2^1");
static_assert(log2_floor(u32{3}) == 1 &&
                  log2_ceil(u32{3}) == 2 &&
                  bit_width(u32{3}) == 2,
              "three sits between 2^1 and 2^2");
static_assert(log2_floor(u32{1024}) == 10 && log2_ceil(u32{1024}) == 10,
              "exact power");
static_assert(log2_floor(u32{1025}) == 10 && log2_ceil(u32{1025}) == 11,
              "just above a power");

static_assert(log2_floor(u8{255}) == 7, "u8 max floors to 7");
static_assert(log2_ceil(u8{255}) == 8,
              "u8 max ceils to 8, which still fits u8");
static_assert(bit_width(u8{255}) == 8, "u8 max needs 8 bits");

static_assert(log2_floor(u16{0x8000}) == 15, "u16 top bit");
static_assert(log2_ceil(u16{0x8001}) == 16,
              "u16 just past the top bit ceils to 16");
static_assert(log2_floor(static_cast<u64>(~u64{0})) == 63,
              "u64 max floors to 63");
static_assert(log2_ceil(static_cast<u64>(~u64{0})) == 64,
              "u64 max ceils to 64");
static_assert(bit_width(static_cast<u64>(~u64{0})) == 64,
              "u64 max needs 64 bits");

static_assert(log_table_holds<u8>(), "u8 logarithm ladder");
static_assert(log_table_holds<u16>(), "u16 logarithm ladder");
static_assert(log_table_holds<u32>(), "u32 logarithm ladder");
static_assert(log_table_holds<u64>(), "u64 logarithm ladder");

// ---------------------------------------------------------------------------
// Return types: T in, T out, so `1 << log2_floor(x)` needs no cast.
// ---------------------------------------------------------------------------

static_assert(std::is_same_v<decltype(log2_floor(u8{1})), u8>,
              "log2_floor keeps the width");
static_assert(std::is_same_v<decltype(log2_ceil(u16{1})), u16>,
              "log2_ceil keeps the width");
static_assert(std::is_same_v<decltype(bit_width(u32{1})), u32>,
              "bit_width keeps the width");
static_assert(std::is_same_v<decltype(log2_floor(u64{1})), u64>,
              "log2_floor keeps u64");
static_assert(std::is_same_v<decltype(align_up<8>(u16{1})), u16>,
              "align_up keeps the width");
static_assert(std::is_same_v<decltype(align_down<8>(u32{1})), u32>,
              "align_down keeps the width");

// ---------------------------------------------------------------------------
// checked_align_up
// ---------------------------------------------------------------------------

static_assert(checked_align_up<16>(u32{0}).has_value(),
              "checked: zero is fine");
static_assert(checked_align_up<16>(u32{0}).value() == 0,
              "checked: zero aligns to zero");
static_assert(checked_align_up<16>(u32{17}).value() == 32,
              "checked: agrees with align_up");

// The last value that still fits: max - (A - 1).
static_assert(
    checked_align_up<16>(static_cast<u32>(0xFFFFFFFFu - 15)).has_value(),
    "checked: the last representable alignment succeeds");
static_assert(checked_align_up<16>(static_cast<u32>(0xFFFFFFFFu - 15))
                      .value() == (0xFFFFFFFFu & ~15u),
              "checked: the last representable alignment is aligned");

// One past it.
static_assert(
    !checked_align_up<16>(static_cast<u32>(0xFFFFFFFFu - 14)).has_value(),
    "checked: one past the last value overflows");
static_assert(checked_align_up<16>(static_cast<u32>(0xFFFFFFFFu - 14))
                      .error() == ArithmeticError::Overflow,
              "checked: the failure is Overflow");
static_assert(!checked_align_up<2>(u8{255}).has_value(),
              "checked: u8 255 cannot align to 2");

// A == 1 can never fail.
static_assert(checked_align_up<1>(static_cast<u64>(~u64{0})).has_value(),
              "checked: A == 1 never overflows");

// ---------------------------------------------------------------------------
// Runtime: the reference comparison over a range, and the same values at run
// time, so an implementation that is only constexpr-correct is caught.
// ---------------------------------------------------------------------------

template<usize A> static void check_reference_over_range()
{
    for (u32 x{0}; x <= 10'000; ++x)
    {
        CHECK(align_up<A>(x) == ref_align_up<A>(x));
        CHECK(align_down<A>(x) == ref_align_down<A>(x));
        CHECK(is_aligned<A>(x) == (ref_align_down<A>(x) == x));
        CHECK(align_up<A>(x) >= x);
        CHECK(align_down<A>(x) <= x);
    }
}

TEST_CASE("align matches a division-based reference over a range")
{
    check_reference_over_range<1>();
    check_reference_over_range<2>();
    check_reference_over_range<4>();
    check_reference_over_range<8>();
    check_reference_over_range<16>();
    check_reference_over_range<64>();
    check_reference_over_range<256>();
    check_reference_over_range<1024>();
    check_reference_over_range<4096>();
}

TEST_CASE("the logarithms agree at run time and at compile time")
{
    for (u32 k{0}; k < 32; ++k)
    {
        u32 const p{u32{1} << k};
        CHECK(log2_floor(p) == k);
        CHECK(log2_ceil(p) == k);
        CHECK(bit_width(p) == k + 1);
    }

    // Values that are not constexpr-quotable go through the same code path.
    u32 volatile zero{0};
    CHECK(log2_floor(static_cast<u32>(zero)) == 0);
    CHECK(bit_width(static_cast<u32>(zero)) == 0);
    CHECK(log2_ceil(static_cast<u32>(zero)) == 0);
}

TEST_CASE("checked_align_up reports overflow instead of wrapping")
{
    auto const ok{checked_align_up<64>(u32{1000})};
    REQUIRE(ok.has_value());
    CHECK(ok.value() == 1024);

    auto const bad{checked_align_up<64>(static_cast<u32>(0xFFFFFFFFu - 62))};
    REQUIRE_FALSE(bad.has_value());
    CHECK(bad.error() == ArithmeticError::Overflow);
}
