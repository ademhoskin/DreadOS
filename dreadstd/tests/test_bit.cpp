// Tests for dreadstd::core::bit -- popcount, clz, ctz, rotl and rotr.
//
// Written from the header's contract, not from its implementation: every case is a sentence from
// the
// @file block or a member's @note turned into an assertion. All of it is `static_assert`: the
// functions are `constexpr`, and the exhaustive case over `u16` is only affordable because the
// compiler evaluates it. The runtime case at the end keeps the header usable with a value the test
// does not spell, which is how a caller uses it.

#include <dreadstd/core/align.hpp>
#include <dreadstd/core/bit.hpp>
#include <dreadstd/core/widths.hpp>

#include <doctest/doctest.h>

using dreadstd::core::bit_width;
using dreadstd::core::clz;
using dreadstd::core::ctz;
using dreadstd::core::popcount;
using dreadstd::core::rotl;
using dreadstd::core::rotr;
using dreadstd::core::u16;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;

namespace
{
/// One test per bit, so this shares nothing with the builtin under test.
///
/// @param value the word to count
/// @return how many of the low 32 bits are set
constexpr auto reference_popcount(u32 value) -> u32
{
    u32 count = 0;
    for (u32 bit = 0; bit < 32; ++bit)
    {
        count += (value >> bit) & 1u;
    }
    return count;
}

/// A reference count for every 16-bit value, built by the recurrence
/// `count(v) == count(v >> 1) + (v & 1)`.
///
/// A table rather than the bit-by-bit reference per value because the constant-expression step
/// limit is finite: 65536 entries cost one addition each, while 65536 calls to a 32-step loop do
/// not evaluate at all.
struct Popcount16Table
{
    u8 counts[1u << 16u] = {};  ///< entry `v` is the number of set bits in `v`
};

/// @return the table, built from the recurrence
constexpr auto make_popcount16_table() -> Popcount16Table
{
    Popcount16Table table{};
    for (u32 raw = 1; raw <= 0xFFFFu; ++raw)
    {
        table.counts[raw] = static_cast<u8>(table.counts[raw >> 1u] + (raw & 1u));
    }
    return table;
}

constexpr Popcount16Table POPCOUNT16 = make_popcount16_table();

/// The table is not trusted because it was built: its low 256 entries are the `u8` answer, which
/// the bit-by-bit reference verifies exhaustively.
///
/// @return whether the table agrees with the reference on all of `u8`
constexpr auto popcount16_table_matches_reference() -> bool
{
    for (u32 raw = 0; raw <= 0xFFu; ++raw)
    {
        if (POPCOUNT16.counts[raw] != static_cast<u8>(reference_popcount(raw)))
        {
            return false;
        }
    }
    return true;
}

/// Every one of the 65536 values, against the table.
///
/// @return whether `popcount` agrees with the reference on all of `u16`
constexpr auto popcount_exhaustive_u16() -> bool
{
    for (u32 raw = 0; raw <= 0xFFFFu; ++raw)
    {
        if (popcount(static_cast<u16>(raw)) != POPCOUNT16.counts[raw])
        {
            return false;
        }
    }
    return true;
}

/// Rotates `value` both ways by every count below the width and checks the inverse returns it.
///
/// @tparam T the word type
/// @param value the word to rotate
/// @return whether both round trips hold at every count
template<typename T> constexpr auto rotations_round_trip(T value) -> bool
{
    constexpr T WIDTH = static_cast<T>(sizeof(T) * 8);
    for (T count = T{}; count < WIDTH; count = static_cast<T>(count + 1))
    {
        if (rotr(rotl(value, count), count) != value)
        {
            return false;
        }
        if (rotl(rotr(value, count), count) != value)
        {
            return false;
        }
        if (popcount(rotl(value, count)) != popcount(value))
        {
            return false;
        }
    }
    return true;
}
}  // namespace

// ---------------------------------------------------------------------------
// popcount: exhaustive over one width, boundary values on the rest
// ---------------------------------------------------------------------------

static_assert(popcount16_table_matches_reference(),
              "the reference table is the bit-by-bit count on all of u8");
static_assert(popcount_exhaustive_u16(), "popcount matches the reference on all of u16");

static_assert(popcount(u8{}) == 0, "the empty word has no set bit");
static_assert(popcount(static_cast<u8>(0xFF)) == 8, "every bit of a byte");
static_assert(popcount(static_cast<u8>(0x80)) == 1, "the top bit counts once");
static_assert(popcount(static_cast<u8>(0x7F)) == 7);
static_assert(popcount(u16{0x8001}) == 2, "both ends of the word");
static_assert(popcount(u32{}) == 0);
static_assert(popcount(~u32{}) == 32u);
static_assert(popcount(u64{}) == 0);
static_assert(popcount(~u64{}) == 64u);
static_assert(popcount(u64{1} << 63u) == 1u, "the top bit of the widest word");

// ---------------------------------------------------------------------------
// clz: zero is the width, and the identities the @file block names hold
// ---------------------------------------------------------------------------

static_assert(clz(static_cast<u8>(0)) == 8, "zero has as many leading zeros as the type has bits");
static_assert(clz(static_cast<u8>(1)) == 7);
static_assert(clz(static_cast<u8>(0x80)) == 0, "the top bit has no leading zero");
static_assert(clz(static_cast<u8>(0xFF)) == 0);

static_assert(clz(u16{}) == 16);
static_assert(clz(u16{1}) == 15);
static_assert(clz(u16{0x8000}) == 0);
static_assert(clz(u16{0xFFFF}) == 0);

static_assert(clz(u32{}) == 32u);
static_assert(clz(u32{1}) == 31);
static_assert(clz(u32{1} << 31u) == 0);
static_assert(clz(~u32{}) == 0);

static_assert(clz(u64{}) == 64u);
static_assert(clz(u64{1}) == 63);
static_assert(clz(u64{1} << 63u) == 0);
static_assert(clz(~u64{}) == 0);

// The two identities the header offers as the reason for defining zero: `bit_width + clz` is the
// width, and `clz == width` is exactly the zero test.
static_assert(bit_width(static_cast<u8>(0)) + clz(static_cast<u8>(0)) == 8);
static_assert(bit_width(static_cast<u8>(0x80)) + clz(static_cast<u8>(0x80)) == 8);
static_assert(bit_width(u32{1}) + clz(u32{1}) == 32u);
static_assert(bit_width(u64{0x0123456789ABCDEFull}) + clz(u64{0x0123456789ABCDEFull}) == 64u);
static_assert(clz(u64{1}) != 64u, "a set bit means fewer leading zeros than the width");

// ---------------------------------------------------------------------------
// ctz: the same boundaries, counted from the other end
// ---------------------------------------------------------------------------

static_assert(ctz(static_cast<u8>(0)) == 8, "zero has as many trailing zeros as the type has bits");
static_assert(ctz(static_cast<u8>(1)) == 0);
static_assert(ctz(static_cast<u8>(0x80)) == 7);
static_assert(ctz(static_cast<u8>(0xFF)) == 0);

static_assert(ctz(u16{}) == 16);
static_assert(ctz(u16{1}) == 0);
static_assert(ctz(u16{0x8000}) == 15);
static_assert(ctz(u16{0xFFFF}) == 0);

static_assert(ctz(u32{}) == 32u);
static_assert(ctz(u32{1} << 31u) == 31);
static_assert(ctz(~u32{}) == 0);

static_assert(ctz(u64{}) == 64u);
static_assert(ctz(u64{1} << 63u) == 63);
static_assert(ctz(~u64{}) == 0);

// For a one-bit word the two scans meet in the middle of the width.
static_assert(clz(u64{1}) + ctz(u64{1}) == 63u);

// ---------------------------------------------------------------------------
// rotl / rotr: known values, the two identity counts, and the modulo
// ---------------------------------------------------------------------------

static_assert(rotl(static_cast<u8>(0x81), static_cast<u8>(1)) == 0x03);
static_assert(rotr(static_cast<u8>(0x81), static_cast<u8>(1)) == 0xC0);
static_assert(rotl(static_cast<u8>(1), static_cast<u8>(7)) == 0x80, "a byte's worth of turns");
static_assert(rotr(static_cast<u8>(1), static_cast<u8>(1)) == 0x80);
static_assert(rotl(static_cast<u16>(0x8001), static_cast<u16>(1)) == 0x0003);

static_assert(rotl(u32{0x12345678}, u32{8}) == 0x34567812u);
static_assert(rotr(u32{0x12345678}, u32{8}) == 0x78123456u);
static_assert(rotl(u64{0x0123456789ABCDEFull}, u64{8}) == 0x23456789ABCDEF01ull);
static_assert(rotr(u64{0x0123456789ABCDEFull}, u64{8}) == 0xEF0123456789ABCDull);

// The two counts that must be the identity.
static_assert(rotl(static_cast<u8>(0x12), static_cast<u8>(0)) == 0x12, "a zero count rotates by 0");
static_assert(rotr(static_cast<u8>(0x12), static_cast<u8>(0)) == 0x12);
static_assert(rotl(static_cast<u8>(0x12), static_cast<u8>(8)) == 0x12,
              "a full turn is the identity");
static_assert(rotr(u32{0xDEADBEEF}, u32{32}) == 0xDEADBEEFu);
static_assert(rotl(u64{0xDEADBEEF01234567ull}, u64{64}) == 0xDEADBEEF01234567ull);

// Above the width the count is a remainder, not an undefined shift.
static_assert(rotl(static_cast<u8>(0x12), static_cast<u8>(9)) ==
                  rotl(static_cast<u8>(0x12), static_cast<u8>(1)),
              "the count is modulo the width");
static_assert(rotr(u32{0x12345678}, u32{40}) == rotr(u32{0x12345678}, u32{8}));
static_assert(rotl(u64{1}, u64{65}) == 2u, "one turn and one bit");

// The full mask is a fixed point of every rotation.
static_assert(rotl(static_cast<u8>(0xFF), static_cast<u8>(3)) == 0xFF);
static_assert(rotr(~u64{}, u64{63}) == ~u64{});

// Round trips: the inverse returns the word at every count, for every width.
static_assert(rotations_round_trip(static_cast<u8>(0x5A)), "u8 round trips");
static_assert(rotations_round_trip(static_cast<u8>(0x01)), "the top bit walks the whole word");
static_assert(rotations_round_trip(u16{0x8001}));
static_assert(rotations_round_trip(u32{0x12345678}));
static_assert(rotations_round_trip(u64{0x0123456789ABCDEFull}));
static_assert(rotations_round_trip(~u64{}));

// ---------------------------------------------------------------------------
// The same claims at run time, on values the compiler does not spell
// ---------------------------------------------------------------------------

TEST_CASE("the bit operations hold on values the test computes")
{
    for (u32 value = 0; value < 0x10000u; value += 257u)
    {
        CHECK(popcount(value) == reference_popcount(value));
        CHECK(bit_width(value) + clz(value) == 32u);
        CHECK(ctz(value) <= 32u);
        CHECK(rotr(rotl(value, 7u), 7u) == value);
        CHECK(popcount(rotr(value, 13u)) == popcount(value));
    }
}

TEST_CASE("zero scans to the width at run time too")
{
    u32 const zero = 0;

    CHECK(clz(zero) == 32u);
    CHECK(ctz(zero) == 32u);
    CHECK(popcount(zero) == 0u);
}
