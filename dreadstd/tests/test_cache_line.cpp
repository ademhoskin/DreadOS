// Tests for dreadstd::core::layout -- cache-line alignment and padding.
//
// Written from the slice's agreed spec: `CACHE_LINE` is 64, `CacheLine<T>` is
// `T` aligned to it, `Padded<T>` is `T` sized to it with `alignof` unchanged.
// The layout claims are `static_assert`s because they are facts about types;
// the runtime cases check the one thing a type cannot: where the objects
// actually are.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/layout.hpp>
#include <dreadstd/core/widths.hpp>

#include <cstddef>
#include <type_traits>

#include <doctest/doctest.h>

using dreadstd::core::Array;
using dreadstd::core::CACHE_LINE;
using dreadstd::core::CacheLine;
using dreadstd::core::Padded;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreadstd::core::usize;

namespace
{
/// A one-word value, smaller than a line.
struct Small
{
    u32 a;
};

/// A value that is already a whole line.
struct OneLine
{
    Array<u8, CACHE_LINE> bytes{};
};

/// A value one byte past a whole line.
struct LinePlusOne
{
    Array<u8, CACHE_LINE + 1> bytes{};
};

/// A value several lines wide, with neither a line nor a multiple of one.
struct HundredBytes
{
    Array<u8, 100> bytes{};
};

/// Two `CacheLine` elements adjacent in memory: the pair is the claim, because
/// a single element says nothing about sharing with the next one.
struct CacheLinePair
{
    CacheLine<u32> first;
    CacheLine<u32> second;
};

/// The same adjacency for `Padded`, whose alignment is the value's.
struct PaddedPair
{
    Padded<u32> first;
    Padded<u32> second;
};

/// Independent of `Padded`: a division-based round up, so a wrongly computed
/// mask cannot agree with itself.
constexpr auto round_up_to_line(usize bytes) noexcept -> usize
{
    return ((bytes + CACHE_LINE - 1) / CACHE_LINE) * CACHE_LINE;
}
}  // namespace

// ---------------------------------------------------------------------------
// CACHE_LINE
// ---------------------------------------------------------------------------

static_assert(
    CACHE_LINE == 64,
    "the line size is 64 on the x86-64 targets this library builds for");

// ---------------------------------------------------------------------------
// CacheLine: aligned to the line, so consecutive elements never share one
// ---------------------------------------------------------------------------

static_assert(alignof(CacheLine<u8>) == CACHE_LINE,
              "even a byte value is line-aligned");
static_assert(alignof(CacheLine<Small>) == CACHE_LINE,
              "the alignment is the wrapper's, not the value's");
static_assert(alignof(CacheLine<u64>) == CACHE_LINE,
              "a value smaller than a line is raised to it");
static_assert(alignof(CacheLine<HundredBytes>) == CACHE_LINE,
              "a wider value keeps the line alignment");

static_assert(sizeof(CacheLine<u8>) == CACHE_LINE,
              "a byte value costs a whole line");
static_assert(sizeof(CacheLine<Small>) == CACHE_LINE,
              "a word value costs a whole line");
static_assert(sizeof(CacheLine<u64>) == CACHE_LINE,
              "a double word still costs one line");
static_assert(sizeof(CacheLine<OneLine>) == CACHE_LINE,
              "an exactly-line-sized value costs one line");
static_assert(sizeof(CacheLine<LinePlusOne>) == 2 * CACHE_LINE,
              "one byte past a line rounds up to two");
static_assert(sizeof(CacheLine<HundredBytes>) == 2 * CACHE_LINE,
              "a value wider than a line rounds up to whole lines");

static_assert(
    sizeof(CacheLinePair) == 2 * CACHE_LINE,
    "two consecutive elements are a line apart, so they never share one");
static_assert(alignof(CacheLinePair) == CACHE_LINE,
              "and every instance of the pair starts on a line boundary");
static_assert(offsetof(CacheLinePair, second) == CACHE_LINE,
              "the second element starts at byte 64");

static_assert(std::is_standard_layout_v<CacheLine<u32>>,
              "the wrapper is a plain aggregate");
static_assert(std::is_trivially_copyable_v<CacheLine<u32>>,
              "a cache-line copy is a byte copy");
static_assert(std::is_trivially_destructible_v<CacheLine<u32>>,
              "no destructor work");

// ---------------------------------------------------------------------------
// Padded: sized to whole lines, alignof unchanged
// ---------------------------------------------------------------------------

static_assert(alignof(Padded<u8>) == alignof(u8),
              "padding does not raise a byte value's alignment");
static_assert(alignof(Padded<Small>) == alignof(Small),
              "padding does not raise a word value's");
static_assert(alignof(Padded<u64>) == alignof(u64),
              "padding does not raise a double word's");
static_assert(alignof(Padded<HundredBytes>) == alignof(HundredBytes),
              "nor a wide value's");

static_assert(sizeof(Padded<u8>) == CACHE_LINE,
              "a byte value padded to a line");
static_assert(sizeof(Padded<Small>) == CACHE_LINE,
              "a word value padded to a line");
static_assert(sizeof(Padded<u64>) == CACHE_LINE,
              "a double word padded to a line");
static_assert(sizeof(Padded<OneLine>) == CACHE_LINE,
              "an exactly-line-sized value gains nothing");
static_assert(sizeof(Padded<LinePlusOne>) == 2 * CACHE_LINE,
              "one byte past a line rounds up to two");
static_assert(sizeof(Padded<HundredBytes>) == 2 * CACHE_LINE,
              "a wide value rounds up to whole lines");

static_assert(sizeof(PaddedPair) == 2 * CACHE_LINE,
              "consecutive elements are a line apart");
static_assert(offsetof(PaddedPair, second) == CACHE_LINE,
              "the second element starts at byte 64");
static_assert(alignof(PaddedPair) == alignof(u32),
              "the pair is only as aligned as its value");

static_assert(std::is_trivially_copyable_v<Padded<u32>>,
              "a padded value is a byte copy");
static_assert(std::is_trivially_destructible_v<Padded<u32>>,
              "no destructor work");

// The padding is the value's size rounded up, not a fixed amount.
static_assert(sizeof(Padded<Small>) == round_up_to_line(sizeof(Small)),
              "the size matches a division-based round up");
static_assert(sizeof(Padded<HundredBytes>) ==
                  round_up_to_line(sizeof(HundredBytes)),
              "including a value wider than one line");

// ---------------------------------------------------------------------------
// Runtime: the values survive the wrapper, and the addresses are a line apart
// ---------------------------------------------------------------------------

TEST_CASE("CacheLine holds its value and aligns every element")
{
    CacheLine<u32> value{.value = 42};
    CHECK(value.value == 42);

    Array<CacheLine<u32>, 4> array{};
    usize index{0};
    for (auto& element : array)
    {
        CHECK(reinterpret_cast<usize>(&element) % CACHE_LINE == 0);
        element.value = static_cast<u32>(index);
        ++index;
    }
    CHECK(array[0].value == 0);
    CHECK(array[3].value == 3);

    auto const first{reinterpret_cast<usize>(&array[0])};
    auto const second{reinterpret_cast<usize>(&array[1])};
    CHECK(second - first == CACHE_LINE);
}

TEST_CASE("Padded holds its value, keeps the value's alignment, and spaces "
          "elements a line")
{
    Padded<u32> value{.value = 7};
    CHECK(value.value == 7);

    alignas(CACHE_LINE) Array<Padded<u32>, 4> array{};
    for (auto& element : array)
    {
        CHECK(reinterpret_cast<usize>(&element) % CACHE_LINE == 0);
        CHECK(reinterpret_cast<usize>(&element) % alignof(Padded<u32>) == 0);
    }

    auto const first{reinterpret_cast<usize>(&array[0])};
    auto const second{reinterpret_cast<usize>(&array[1])};
    CHECK(second - first == CACHE_LINE);
}
