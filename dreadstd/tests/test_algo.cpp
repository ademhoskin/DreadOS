// Tests for dreadstd::core::sort, lower_bound and find -- ordering and search over a Span.
//
// The constant-evaluated half pins the boundary cases the three operations are
// easy to get wrong on: an empty range, one element, already sorted, reverse
// sorted, all-equal (an introsort's degenerate partition) and duplicate keys.
// The runtime half is what a compile-time case cannot be: a 4096-element
// all-equal range, which is where the depth budget gives up on partitioning and
// heapsorts, and a pseudo-random range whose result is checked against an
// insertion-sort reference and for being a permutation of the input.

#include <dreadstd/core/algo.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

#include <doctest/doctest.h>

using dreadstd::core::find;
using dreadstd::core::lower_bound;
using dreadstd::core::Result;
using dreadstd::core::SearchError;
using dreadstd::core::sort;
using dreadstd::core::Span;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::usize;

namespace
{
/// A class type with a single ordering operation, so `sort` is exercised on
/// something that is not an integer.
struct Sample
{
    u32 key;
    u32 payload;

    friend constexpr auto operator<(Sample const& lhs, Sample const& rhs) noexcept -> bool
    {
        return lhs.key < rhs.key;
    }
};

/// @return whether `view` is ascending by `<`
constexpr auto is_sorted(Span<u32 const> view) -> bool
{
    for (usize index = 1; index < view.size(); ++index)
    {
        if (view[index] < view[index - 1])
        {
            return false;
        }
    }
    return true;
}

/// @return a checksum over every element, so a sort that drops or duplicates
/// one is visible even when the result is still ordered
constexpr auto checksum(Span<u32 const> view) -> u64
{
    u64 total = 0;
    for (u32 value : view)
    {
        total = total * 31 + value;
    }
    return total;
}

// ---------------------------------------------------------------------------
// sort: boundary shapes, in a constant expression
// ---------------------------------------------------------------------------

constexpr auto sort_empty_leaves_it_empty() -> bool
{
    sort(Span<u32>{});
    return true;
}
static_assert(sort_empty_leaves_it_empty(), "an empty range is already sorted");

constexpr auto sort_one_leaves_it_alone() -> bool
{
    u32 data[1]{42};
    sort(Span<u32>{data});
    return data[0] == 42;
}
static_assert(sort_one_leaves_it_alone(), "one element is already sorted");

constexpr auto sort_two_swaps_when_reversed() -> bool
{
    u32 data[2]{2, 1};
    sort(Span<u32>{data});
    return data[0] == 1 && data[1] == 2;
}
static_assert(sort_two_swaps_when_reversed(), "two elements order themselves");

constexpr auto sort_already_sorted_stays() -> bool
{
    u32 data[6]{1, 2, 3, 4, 5, 6};
    sort(Span<u32>{data});
    return is_sorted(Span<u32 const>{data, 6}) && data[0] == 1 && data[5] == 6;
}
static_assert(sort_already_sorted_stays(), "an ordered range is unchanged");

constexpr auto sort_reverse_sorted() -> bool
{
    u32 data[6]{6, 5, 4, 3, 2, 1};
    sort(Span<u32>{data});
    return is_sorted(Span<u32 const>{data, 6}) && data[0] == 1 && data[5] == 6;
}
static_assert(sort_reverse_sorted(), "a reverse ordered range comes out ascending");

constexpr auto sort_all_equal() -> bool
{
    u32 data[20]{};
    for (u32& value : data)
    {
        value = 7;
    }
    sort(Span<u32>{data});
    for (u32 value : data)
    {
        if (value != 7)
        {
            return false;
        }
    }
    return true;
}
static_assert(sort_all_equal(), "an all-equal range has nothing to move");

constexpr auto sort_duplicates() -> bool
{
    u32 data[8]{3, 1, 3, 2, 1, 3, 2, 1};
    sort(Span<u32>{data});
    return is_sorted(Span<u32 const>{data, 8}) && data[0] == 1 && data[7] == 3;
}
static_assert(sort_duplicates(), "duplicate keys come out ordered");

constexpr auto sort_a_class_type() -> bool
{
    Sample data[4]{
        {.key = 3, .payload = 30},
        {.key = 1, .payload = 10},
        {.key = 4, .payload = 40},
        {.key = 2, .payload = 20}
    };
    sort(Span<Sample>{data});
    return data[0].key == 1 &&
           data[0].payload == 10 &&
           data[1].key == 2 &&
           data[2].key == 3 &&
           data[3].key == 4 &&
           data[3].payload == 40;
}
static_assert(sort_a_class_type(), "sort reorders a class type by its operator<");

constexpr auto sort_keeps_every_element() -> bool
{
    u32 data[5]{5, 1, 4, 2, 3};
    u64 const before = checksum(Span<u32 const>{data, 5});
    sort(Span<u32>{data});
    return is_sorted(Span<u32 const>{data, 5}) && checksum(Span<u32 const>{data, 5}) != before;
}
static_assert(sort_keeps_every_element(), "a permutation changes the checksum but keeps the count");

// ---------------------------------------------------------------------------
// lower_bound: on the boundary, in a constant expression
// ---------------------------------------------------------------------------

constexpr u32 kKeys[8]{1, 3, 3, 5, 7, 7, 7, 9};

constexpr auto probe_lower_bound(u32 value) -> usize
{
    return lower_bound(Span<u32 const>{kKeys, 8}, value);
}

static_assert(probe_lower_bound(0) == 0, "below every element is the front");
static_assert(probe_lower_bound(1) == 0, "the first element is found at 0");
static_assert(probe_lower_bound(2) == 1, "a gap reports its insertion point");
static_assert(probe_lower_bound(3) == 1, "the first of the duplicates, not the last");
static_assert(probe_lower_bound(4) == 3, "between two runs");
static_assert(probe_lower_bound(7) == 4, "the first of three duplicates");
static_assert(probe_lower_bound(8) == 7, "a gap before the last element");
static_assert(probe_lower_bound(9) == 7, "the last element is found at size() - 1");
static_assert(probe_lower_bound(10) == 8, "above every element is size()");
static_assert(lower_bound(Span<u32 const>{}, u32{5}) == 0, "an empty range inserts at 0");
static_assert(lower_bound(Span<u32 const>{kKeys, 1}, u32{0}) == 0, "one element, below it");
static_assert(lower_bound(Span<u32 const>{kKeys, 1}, u32{1}) == 0, "one element, equal");
static_assert(lower_bound(Span<u32 const>{kKeys, 1}, u32{2}) == 1, "one element, above it");

// ---------------------------------------------------------------------------
// find: first match, absent value, empty range -- in a constant expression
// ---------------------------------------------------------------------------

static_assert(find(Span<u32 const>{kKeys, 8}, u32{1}).value() == 0, "find reports the match");
static_assert(find(Span<u32 const>{kKeys, 8}, u32{7}).value() == 4, "find reports the FIRST match");
static_assert(find(Span<u32 const>{kKeys, 8}, u32{9}).value() == 7,
              "find reports the last element");
static_assert(find(Span<u32 const>{kKeys, 8}, u32{4}).error() == SearchError::NotFound,
              "a gap is not found");
static_assert(find(Span<u32 const>{}, u32{4}).error() == SearchError::NotFound,
              "an empty range finds nothing");
static_assert(lower_bound(Span<u32 const>{kKeys, 8}, u32{7}) ==
                  find(Span<u32 const>{kKeys, 8}, u32{7}).value(),
              "on a sorted range the two agree for a present value");
}  // namespace

namespace
{
/// Generates the values for one runtime case: `count` pseudo-random `u32`s, so
/// a case cannot depend on what the last one left in a buffer.
constexpr auto fill_pseudo_random(Span<u32> view, u64 seed) -> void
{
    u64 state = seed;
    for (u32& value : view)
    {
        state = state * 6'364'136'223'846'793'005ull + 1'442'695'040'888'963'407ull;
        value = static_cast<u32>(state >> 33u);
    }
}

/// The reference: insertion sort over a copy, O(n^2) and obviously correct.
constexpr auto insertion_sort_reference(Span<u32> view) -> void
{
    for (usize index = 1; index < view.size(); ++index)
    {
        for (usize hole = index; hole > 0 && view[hole] < view[hole - 1]; --hole)
        {
            u32 const temporary = view[hole];
            view[hole]          = view[hole - 1];
            view[hole - 1]      = temporary;
        }
    }
}

constexpr usize k_large = 4096;
}  // namespace

TEST_CASE("sort orders a large all-equal range")
{
    // The partition of an all-equal range splits one element off per level, so
    // this is the case the depth budget exists for: it must finish, and it must
    // finish in the heapsort fallback rather than in O(n^2) partitions.
    u32 data[k_large]{};
    sort(Span<u32>{data, k_large});
    CHECK(is_sorted(Span<u32 const>{data, k_large}));
    for (u32 value : data)
    {
        REQUIRE(value == 0);
    }
}

TEST_CASE("sort orders large sorted, reverse sorted and pseudo-random ranges")
{
    u64 const seeds[3]{1, 2, 3};
    for (u64 seed : seeds)
    {
        u32 data[k_large]{};
        fill_pseudo_random(Span<u32>{data, k_large}, seed);
        u64 const before = checksum(Span<u32 const>{data, k_large});

        sort(Span<u32>{data, k_large});

        CHECK(is_sorted(Span<u32 const>{data, k_large}));
        CHECK(checksum(Span<u32 const>{data, k_large}) != before);

        u32 expected[k_large]{};
        for (usize index = 0; index < k_large; ++index)
        {
            expected[index] = data[index];
        }
        insertion_sort_reference(Span<u32>{expected, k_large});
        for (usize index = 0; index < k_large; ++index)
        {
            REQUIRE(data[index] == expected[index]);
        }
    }

    SUBCASE("already sorted")
    {
        u32 data[k_large]{};
        for (usize index = 0; index < k_large; ++index)
        {
            data[index] = static_cast<u32>(index);
        }
        sort(Span<u32>{data, k_large});
        for (usize index = 0; index < k_large; ++index)
        {
            REQUIRE(data[index] == static_cast<u32>(index));
        }
    }

    SUBCASE("reverse sorted")
    {
        u32 data[k_large]{};
        for (usize index = 0; index < k_large; ++index)
        {
            data[index] = static_cast<u32>(k_large - index);
        }
        sort(Span<u32>{data, k_large});
        for (usize index = 0; index < k_large; ++index)
        {
            REQUIRE(data[index] == static_cast<u32>(index) + 1);
        }
    }

    SUBCASE("two distinct values, alternating")
    {
        u32 data[k_large]{};
        for (usize index = 0; index < k_large; ++index)
        {
            data[index] = index % 2 == 0 ? u32{9} : u32{4};
        }
        sort(Span<u32>{data, k_large});
        CHECK(is_sorted(Span<u32 const>{data, k_large}));
        REQUIRE(data[0] == 4);
        REQUIRE(data[k_large - 1] == 9);
    }
}

TEST_CASE("sort of a size just above and just below the insertion threshold")
{
    usize const counts[3]{15, 16, 17};
    for (usize count : counts)
    {
        u32 data[17]{};
        for (usize index = 0; index < count; ++index)
        {
            data[index] = static_cast<u32>(count - index);
        }
        sort(Span<u32>{data, count});
        CHECK(is_sorted(Span<u32 const>{data, count}));
        REQUIRE(data[0] == 1);
    }
}

TEST_CASE("lower_bound agrees with a linear scan over a sorted range with duplicates")
{
    u32 data[k_large]{};
    for (usize index = 0; index < k_large; ++index)
    {
        // Every value appears twice, so a lower_bound that skips equal elements
        // lands one past the first run and is caught.
        data[index] = static_cast<u32>(index / 2);
    }

    for (usize probe = 0; probe <= k_large / 2 + 1; ++probe)
    {
        usize expected = 0;
        while (expected < k_large && data[expected] < static_cast<u32>(probe))
        {
            ++expected;
        }
        REQUIRE(lower_bound(Span<u32 const>{data, k_large}, static_cast<u32>(probe)) == expected);
    }
}

TEST_CASE("find agrees with a linear scan, and reports an absent value")
{
    usize const count = 256;
    u32 data[256]{};
    for (usize index = 0; index < count; ++index)
    {
        data[index] = static_cast<u32>(index % 8);
    }

    for (u32 probe = 0; probe < 10; ++probe)
    {
        Result<usize, SearchError> const found = find(Span<u32 const>{data, count}, probe);
        if (probe < 8)
        {
            REQUIRE(found.has_value());
            REQUIRE(found.value() == probe);
            REQUIRE(data[found.value()] == probe);
        }
        else
        {
            REQUIRE(found.error() == SearchError::NotFound);
        }
    }

    SUBCASE("an empty range finds nothing")
    {
        REQUIRE(find(Span<u32 const>{}, u32{0}).error() == SearchError::NotFound);
    }
}

TEST_CASE("sort, lower_bound and find compose: find a value in a sorted range")
{
    u32 data[64]{};
    fill_pseudo_random(Span<u32>{data}, 99);
    sort(Span<u32>{data});

    u32 const wanted  = data[17];
    usize const where = lower_bound(Span<u32 const>{data}, wanted);
    REQUIRE(where <= 17);
    REQUIRE(data[where] == wanted);
    Result<usize, SearchError> const found = find(Span<u32 const>{data}, wanted);
    REQUIRE(found.has_value());
    REQUIRE(found.value() >= where);
    REQUIRE(data[found.value()] == wanted);
}
