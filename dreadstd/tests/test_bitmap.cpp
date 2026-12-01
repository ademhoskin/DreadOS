// Tests for dreadstd::core::Bitmap -- a fixed set of N bits in 64-bit words.
//
// Written from the header's contract: each case is a sentence from the @file
// block or a member's @post. Most of the surface is `constexpr`, so the
// assertions below are `static_assert`s; the runtime case exists to show the
// same type working on a count that arrived at run time.

#include <dreadstd/core/bitmap.hpp>
#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/widths.hpp>

#include <doctest/doctest.h>

using dreadstd::core::Bitmap;
using dreadstd::core::BitmapError;
using dreadstd::core::detail::is_trivially_copyable_v;
using dreadstd::core::u64;

namespace
{
/// Setting and testing one bit is the whole contract of `set` and `test`.
constexpr auto set_and_test() -> bool
{
    Bitmap<8> bits{};
    bits.set(3);
    return bits.test(3) && !bits.test(2) && bits.count() == 1;
}

/// Clearing removes only the named bit.
constexpr auto clear_leaves_neighbours() -> bool
{
    Bitmap<8> bits{};
    bits.set(1);
    bits.set(2);
    bits.clear(2);
    return bits.test(1) && !bits.test(2) && bits.count() == 1;
}

/// Every bit number in a full word is addressable, including the edges.
constexpr auto word_edges() -> bool
{
    Bitmap<64> bits{};
    bits.set(0);
    bits.set(63);
    return bits.test(0) && bits.test(63) && bits.count() == 2;
}

/// `find_first` reports the lowest set bit, across a word boundary.
constexpr auto find_first_across_words() -> bool
{
    Bitmap<130> bits{};
    bits.set(0);
    bits.set(63);
    bits.set(64);
    bits.set(129);

    if (bits.find_first().value() != 0)
    {
        return false;
    }
    bits.clear(0);
    if (bits.find_first().value() != 63)
    {
        return false;
    }
    bits.clear(63);
    if (bits.find_first().value() != 64)
    {
        return false;
    }
    bits.clear(64);
    return bits.find_first().value() == 129;
}

/// The empty bitmap says so through every question that can ask it.
constexpr auto empty_answers() -> bool
{
    Bitmap<65> bits{};
    return bits.none() &&
           !bits.any() &&
           bits.count() == 0 &&
           bits.find_first().error() == BitmapError::NotFound;
}

/// `clear_all` returns a populated bitmap to the empty state.
constexpr auto clear_all_empties() -> bool
{
    Bitmap<70> bits{};
    bits.set(0);
    bits.set(69);
    bits.clear_all();
    return bits.none() && bits.count() == 0;
}

/// A copy carries the same bits: the type is trivially copyable.
constexpr auto copy_preserves() -> bool
{
    Bitmap<70> source{};
    source.set(5);
    source.set(69);
    Bitmap<70> const copy{source};
    return copy.test(5) && copy.test(69) && copy.count() == 2;
}

/// Setting the same bit twice is not an error and does not change the count.
constexpr auto set_is_idempotent() -> bool
{
    Bitmap<8> bits{};
    bits.set(4);
    bits.set(4);
    return bits.count() == 1;
}
}  // namespace

static_assert(set_and_test(), "set makes test true; the other bits stay clear");
static_assert(clear_leaves_neighbours(), "clear removes one bit");
static_assert(word_edges(), "bit 0 and bit 63 both work");
static_assert(find_first_across_words(), "find_first crosses a word boundary");
static_assert(empty_answers(),
              "an all-zero bitmap is none(), not any(), NotFound");
static_assert(clear_all_empties(), "clear_all clears every word");
static_assert(copy_preserves(), "a copy carries the same bits");
static_assert(set_is_idempotent(), "setting a set bit is not an error");

// ---------------------------------------------------------------------------
// Layout and triviality
// ---------------------------------------------------------------------------

static_assert(sizeof(Bitmap<1>) == sizeof(u64), "one bit still costs one word");
static_assert(sizeof(Bitmap<64>) == sizeof(u64),
              "a full word is the same one word");
static_assert(sizeof(Bitmap<65>) == 2 * sizeof(u64),
              "one bit past a word costs a second");
static_assert(sizeof(Bitmap<128>) == 2 * sizeof(u64),
              "two full words, no more");
static_assert(alignof(Bitmap<65>) == alignof(u64),
              "the words set the alignment");
static_assert(is_trivially_copyable_v<Bitmap<64>>,
              "a bitmap is copied as bytes");
static_assert(is_trivially_copyable_v<Bitmap<130>>);

// ---------------------------------------------------------------------------
// The runtime half: a count that is not a literal at the call site.
// ---------------------------------------------------------------------------

TEST_CASE("a bitmap filled from run-time indices counts and finds them")
{
    using dreadstd::core::usize;
    usize const count{67};
    Bitmap<128> bits{};

    for (usize index{0}; index < count; index += 2)
    {
        bits.set(index);
    }

    CHECK(bits.count() == (count + 1) / 2);
    CHECK(bits.any());
    CHECK_FALSE(bits.none());
    CHECK(bits.find_first().value() == 0);
    CHECK(bits.test(66));
    CHECK_FALSE(bits.test(65));

    bits.clear_all();
    CHECK(bits.none());
    CHECK(bits.find_first().error() == BitmapError::NotFound);
}
