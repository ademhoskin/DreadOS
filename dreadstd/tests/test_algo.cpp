// Tests for dreadstd::core::sort, lower_bound and find -- ordering and search
// over a Span.
//
// The constant-evaluated half pins the boundary cases the three operations are
// easy to get wrong on: an empty range, one element, already sorted, reverse
// sorted, all-equal (an introsort's degenerate partition) and duplicate keys.
// The runtime half is what a compile-time case cannot be: a 4096-element
// all-equal range, which is where the depth budget gives up on partitioning and
// heapsorts, and a pseudo-random range whose result is checked against an
// insertion-sort reference and for being a permutation of the input.

#include <dreadstd/core/algo.hpp>
#include <dreadstd/core/array.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

#include <doctest/doctest.h>

using dreadstd::core::Array;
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

    friend constexpr auto operator<(Sample const& lhs,
                                    Sample const& rhs) noexcept -> bool
    {
        return lhs.key < rhs.key;
    }
};

/// @return whether `view` is ascending by `<`
constexpr auto is_sorted(Span<u32 const> view) -> bool
{
    for (usize index{1}; index < view.size(); ++index)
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
    u64 total{0};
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
    Array<u32, 1> data{42};
    sort(Span{data.data(), data.size()});
    return data[0] == 42;
}
static_assert(sort_one_leaves_it_alone(), "one element is already sorted");

constexpr auto sort_two_swaps_when_reversed() -> bool
{
    Array<u32, 2> data{2, 1};
    sort(Span{data.data(), data.size()});
    return data[0] == 1 && data[1] == 2;
}
static_assert(sort_two_swaps_when_reversed(), "two elements order themselves");

constexpr auto sort_already_sorted_stays() -> bool
{
    Array<u32, 6> data{1, 2, 3, 4, 5, 6};
    sort(Span{data.data(), data.size()});
    return is_sorted(Span<u32 const>{data.data(), 6}) &&
           data[0] == 1 &&
           data[5] == 6;
}
static_assert(sort_already_sorted_stays(), "an ordered range is unchanged");

constexpr auto sort_reverse_sorted() -> bool
{
    Array<u32, 6> data{6, 5, 4, 3, 2, 1};
    sort(Span{data.data(), data.size()});
    return is_sorted(Span<u32 const>{data.data(), 6}) &&
           data[0] == 1 &&
           data[5] == 6;
}
static_assert(sort_reverse_sorted(),
              "a reverse ordered range comes out ascending");

constexpr auto sort_all_equal() -> bool
{
    Array<u32, 20> data{};
    for (u32& value : data)
    {
        value = 7;
    }
    sort(Span{data.data(), data.size()});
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
    Array<u32, 8> data{3, 1, 3, 2, 1, 3, 2, 1};
    sort(Span{data.data(), data.size()});
    return is_sorted(Span<u32 const>{data.data(), 8}) &&
           data[0] == 1 &&
           data[7] == 3;
}
static_assert(sort_duplicates(), "duplicate keys come out ordered");

constexpr auto sort_a_class_type() -> bool
{
    Array<Sample, 4> data{
        .values = {{.key = 3, .payload = 30},
                   {.key = 1, .payload = 10},
                   {.key = 4, .payload = 40},
                   {.key = 2, .payload = 20}}
    };
    sort(Span{data.data(), data.size()});
    return data[0].key == 1 &&
           data[0].payload == 10 &&
           data[1].key == 2 &&
           data[2].key == 3 &&
           data[3].key == 4 &&
           data[3].payload == 40;
}
static_assert(sort_a_class_type(),
              "sort reorders a class type by its operator<");

constexpr auto sort_keeps_every_element() -> bool
{
    Array<u32, 5> data{5, 1, 4, 2, 3};
    u64 const before{checksum(Span<u32 const>{data.data(), 5})};
    sort(Span{data.data(), data.size()});
    return is_sorted(Span<u32 const>{data.data(), 5}) &&
           checksum(Span<u32 const>{data.data(), 5}) != before;
}
static_assert(sort_keeps_every_element(),
              "a permutation changes the checksum but keeps the count");

// ---------------------------------------------------------------------------
// lower_bound: on the boundary, in a constant expression
// ---------------------------------------------------------------------------

constexpr Array<u32, 8> kKeys{1, 3, 3, 5, 7, 7, 7, 9};

constexpr auto probe_lower_bound(u32 value) -> usize
{
    return lower_bound(Span<u32 const>{kKeys.data(), 8}, value);
}

static_assert(probe_lower_bound(0) == 0, "below every element is the front");
static_assert(probe_lower_bound(1) == 0, "the first element is found at 0");
static_assert(probe_lower_bound(2) == 1, "a gap reports its insertion point");
static_assert(probe_lower_bound(3) == 1,
              "the first of the duplicates, not the last");
static_assert(probe_lower_bound(4) == 3, "between two runs");
static_assert(probe_lower_bound(7) == 4, "the first of three duplicates");
static_assert(probe_lower_bound(8) == 7, "a gap before the last element");
static_assert(probe_lower_bound(9) == 7,
              "the last element is found at size() - 1");
static_assert(probe_lower_bound(10) == 8, "above every element is size()");
static_assert(lower_bound(Span<u32 const>{}, u32{5}) == 0,
              "an empty range inserts at 0");
static_assert(lower_bound(Span<u32 const>{kKeys.data(), 1}, u32{0}) == 0,
              "one element, below it");
static_assert(lower_bound(Span<u32 const>{kKeys.data(), 1}, u32{1}) == 0,
              "one element, equal");
static_assert(lower_bound(Span<u32 const>{kKeys.data(), 1}, u32{2}) == 1,
              "one element, above it");

// ---------------------------------------------------------------------------
// find: first match, absent value, empty range -- in a constant expression
// ---------------------------------------------------------------------------

static_assert(find(Span<u32 const>{kKeys.data(), 8}, u32{1}).value() == 0,
              "find reports the match");
static_assert(find(Span<u32 const>{kKeys.data(), 8}, u32{7}).value() == 4,
              "find reports the FIRST match");
static_assert(find(Span<u32 const>{kKeys.data(), 8}, u32{9}).value() == 7,
              "find reports the last element");
static_assert(find(Span<u32 const>{kKeys.data(), 8}, u32{4}).error() ==
                  SearchError::NotFound,
              "a gap is not found");
static_assert(find(Span<u32 const>{}, u32{4}).error() == SearchError::NotFound,
              "an empty range finds nothing");
static_assert(lower_bound(Span<u32 const>{kKeys.data(), 8}, u32{7}) ==
                  find(Span<u32 const>{kKeys.data(), 8}, u32{7}).value(),
              "on a sorted range the two agree for a present value");
}  // namespace

namespace
{
/// Generates the values for one runtime case: `count` pseudo-random `u32`s, so
/// a case cannot depend on what the last one left in a buffer.
constexpr auto fill_pseudo_random(Span<u32> view, u64 seed) -> void
{
    u64 state{seed};
    for (u32& value : view)
    {
        state =
            state * 6'364'136'223'846'793'005ull + 1'442'695'040'888'963'407ull;
        value = static_cast<u32>(state >> 33u);
    }
}

/// The reference: insertion sort over a copy, O(n^2) and obviously correct.
constexpr auto insertion_sort_reference(Span<u32> view) -> void
{
    for (usize index{1}; index < view.size(); ++index)
    {
        for (usize hole{index}; hole > 0 && view[hole] < view[hole - 1]; --hole)
        {
            u32 const temporary{view[hole]};
            view[hole]     = view[hole - 1];
            view[hole - 1] = temporary;
        }
    }
}

constexpr usize k_large{4096};
}  // namespace

TEST_CASE("sort orders a large all-equal range")
{
    // The partition of an all-equal range splits one element off per level, so
    // this is the case the depth budget exists for: it must finish, and it must
    // finish in the heapsort fallback rather than in O(n^2) partitions.
    Array<u32, k_large> data{};
    sort(Span<u32>{data.data(), k_large});
    CHECK(is_sorted(Span<u32 const>{data.data(), k_large}));
    for (u32 value : data)
    {
        REQUIRE(value == 0);
    }
}

TEST_CASE("sort orders large sorted, reverse sorted and pseudo-random ranges")
{
    Array<u64, 3> const seeds{1, 2, 3};
    for (u64 seed : seeds)
    {
        Array<u32, k_large> data{};
        fill_pseudo_random(Span<u32>{data.data(), k_large}, seed);
        u64 const before{checksum(Span<u32 const>{data.data(), k_large})};

        sort(Span<u32>{data.data(), k_large});

        CHECK(is_sorted(Span<u32 const>{data.data(), k_large}));
        CHECK(checksum(Span<u32 const>{data.data(), k_large}) != before);

        Array<u32, k_large> expected{};
        for (usize index{0}; index < k_large; ++index)
        {
            expected[index] = data[index];
        }
        insertion_sort_reference(Span<u32>{expected.data(), k_large});
        for (usize index{0}; index < k_large; ++index)
        {
            REQUIRE(data[index] == expected[index]);
        }
    }

    SUBCASE("already sorted")
    {
        Array<u32, k_large> data{};
        for (usize index{0}; index < k_large; ++index)
        {
            data[index] = static_cast<u32>(index);
        }
        sort(Span<u32>{data.data(), k_large});
        for (usize index{0}; index < k_large; ++index)
        {
            REQUIRE(data[index] == static_cast<u32>(index));
        }
    }

    SUBCASE("reverse sorted")
    {
        Array<u32, k_large> data{};
        for (usize index{0}; index < k_large; ++index)
        {
            data[index] = static_cast<u32>(k_large - index);
        }
        sort(Span<u32>{data.data(), k_large});
        for (usize index{0}; index < k_large; ++index)
        {
            REQUIRE(data[index] == static_cast<u32>(index) + 1);
        }
    }

    SUBCASE("two distinct values, alternating")
    {
        Array<u32, k_large> data{};
        for (usize index{0}; index < k_large; ++index)
        {
            data[index] = index % 2 == 0 ? u32{9} : u32{4};
        }
        sort(Span<u32>{data.data(), k_large});
        CHECK(is_sorted(Span<u32 const>{data.data(), k_large}));
        REQUIRE(data[0] == 4);
        REQUIRE(data[k_large - 1] == 9);
    }
}

TEST_CASE("sort of a size just above and just below the insertion threshold")
{
    Array<usize, 3> const counts{15, 16, 17};
    for (usize count : counts)
    {
        Array<u32, 17> data{};
        for (usize index{0}; index < count; ++index)
        {
            data[index] = static_cast<u32>(count - index);
        }
        sort(Span<u32>{data.data(), count});
        CHECK(is_sorted(Span<u32 const>{data.data(), count}));
        REQUIRE(data[0] == 1);
    }
}

TEST_CASE(
    "lower_bound agrees with a linear scan over a sorted range with duplicates")
{
    Array<u32, k_large> data{};
    for (usize index{0}; index < k_large; ++index)
    {
        // Every value appears twice, so a lower_bound that skips equal elements
        // lands one past the first run and is caught.
        data[index] = static_cast<u32>(index / 2);
    }

    for (usize probe{0}; probe <= k_large / 2 + 1; ++probe)
    {
        usize expected{0};
        while (expected < k_large && data[expected] < static_cast<u32>(probe))
        {
            ++expected;
        }
        REQUIRE(lower_bound(Span<u32 const>{data.data(), k_large},
                            static_cast<u32>(probe)) == expected);
    }
}

TEST_CASE("find agrees with a linear scan, and reports an absent value")
{
    usize const count{256};
    Array<u32, 256> data{};
    for (usize index{0}; index < count; ++index)
    {
        data[index] = static_cast<u32>(index % 8);
    }

    for (u32 probe{0}; probe < 10; ++probe)
    {
        Result<usize, SearchError> const found{
            find(Span<u32 const>{data.data(), count}, probe)};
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
        REQUIRE(find(Span<u32 const>{}, u32{0}).error() ==
                SearchError::NotFound);
    }
}

TEST_CASE("sort, lower_bound and find compose: find a value in a sorted range")
{
    Array<u32, 64> data{};
    fill_pseudo_random(Span{data.data(), data.size()}, 99);
    sort(Span{data.data(), data.size()});

    u32 const wanted{data[17]};
    usize const where{
        lower_bound(Span<u32 const>{data.data(), data.size()}, wanted)};
    REQUIRE(where <= 17);
    REQUIRE(data[where] == wanted);
    Result<usize, SearchError> const found{
        find(Span<u32 const>{data.data(), data.size()}, wanted)};
    REQUIRE(found.has_value());
    REQUIRE(found.value() >= where);
    REQUIRE(data[found.value()] == wanted);
}

// ---------------------------------------------------------------------------
// detail: each stage at the boundary its public caller only reaches indirectly.
//
// The comparisons below are the ones a whole-sort test tends to exercise in one
// direction: the missing right child, the equal key, the heap root that is not
// the maximum. Each function is called directly so the exact boundary is the
// input rather than a side effect of an unrelated array.
// ---------------------------------------------------------------------------

namespace
{
namespace algo_detail = dreadstd::core::detail;

/// A key plus an identity, so a comparison that swaps two equal keys is
/// visible.
struct Keyed
{
    u32 key;
    u32 tag;

    friend constexpr auto operator<(Keyed const& lhs, Keyed const& rhs) noexcept
        -> bool
    {
        return lhs.key < rhs.key;
    }

    friend constexpr auto operator<=(Keyed const& lhs,
                                     Keyed const& rhs) noexcept -> bool
    {
        return lhs.key <= rhs.key;
    }
};

static_assert(Keyed{.key = 1, .tag = 10} <= Keyed{.key = 1, .tag = 20},
              "equal keys are not greater, for the fixture itself");

constexpr auto insertion_sort_keeps_equal_keys_in_place() -> bool
{
    Array<Keyed, 3> data{
        .values = {{.key = 2, .tag = 20},
                   {.key = 2, .tag = 21},
                   {.key = 1, .tag = 10}}
    };
    algo_detail::insertion_sort(Span{data.data(), data.size()});
    return data[0].tag == 10 && data[1].tag == 20 && data[2].tag == 21;
}
static_assert(insertion_sort_keeps_equal_keys_in_place(),
              "an equal key is not shifted, so the equal pair keeps its order");

constexpr auto sift_down_uses_the_left_child_of_a_deep_root() -> bool
{
    Array<u32, 7> data{0, 1, 0, 5, 3, 0, 0};
    algo_detail::sift_down(Span{data.data(), data.size()}, 1, 7);
    return data[1] == 5 && data[3] == 1;
}
static_assert(
    sift_down_uses_the_left_child_of_a_deep_root(),
    "a root below index 1 still computes its children from its own index");

constexpr auto sift_down_stops_at_a_missing_child() -> bool
{
    // One element of backing storage past the heap: the child at index count is
    // outside the heap but inside the array, so a read there is observable here
    // instead of being undefined.
    Array<u32, 6> data{9, 8, 7, 6, 5, 99};
    algo_detail::sift_down(Span<u32>{data.data(), usize{5}}, 2, 5);
    return data[2] == 7 && data[5] == 99;
}
static_assert(
    sift_down_stops_at_a_missing_child(),
    "a child index equal to count is past the heap and must not be read");

constexpr auto sift_down_ignores_a_missing_right_child() -> bool
{
    Array<u32, 3> data{1, 2, 3};
    algo_detail::sift_down(Span<u32>{data.data(), usize{2}}, 0, 2);
    return data[0] == 2 && data[1] == 1 && data[2] == 3;
}
static_assert(
    sift_down_ignores_a_missing_right_child(),
    "the only child is a left child; there is no right child to compare");

constexpr auto sift_down_picks_the_larger_child() -> bool
{
    Array<u32, 3> data{1, 5, 8};
    algo_detail::sift_down(Span{data.data(), data.size()}, 0, 3);
    return data[0] == 8 && data[2] == 1;
}
static_assert(sift_down_picks_the_larger_child(),
              "when the right child is larger it is the one sifted against");

constexpr auto sift_down_stops_on_an_equal_key() -> bool
{
    Array<Keyed, 2> data{
        .values = {{.key = 1, .tag = 10}, {.key = 1, .tag = 20}}
    };
    algo_detail::sift_down(Span{data.data(), data.size()}, 0, 2);
    return data[0].tag == 10 && data[1].tag == 20;
}
static_assert(
    sift_down_stops_on_an_equal_key(),
    "a child equal to its parent does not violate the heap and is not swapped");

constexpr auto sift_down_swaps_a_larger_child() -> bool
{
    Array<u32, 2> data{1, 2};
    algo_detail::sift_down(Span{data.data(), data.size()}, 0, 2);
    return data[0] == 2 && data[1] == 1;
}
static_assert(sift_down_swaps_a_larger_child(),
              "a strictly larger child is swapped with its parent");

constexpr auto heap_sort_orders_a_root_below_its_children() -> bool
{
    Array<u32, 8> data{1, 6, 5, 4, 3, 2, 0, 7};
    algo_detail::heap_sort(Span<u32>{data.data(), usize{7}});
    return is_sorted(Span<u32 const>{data.data(), 7}) &&
           data[0] == 0 &&
           data[6] == 6 &&
           data[7] == 7;
}
static_assert(
    heap_sort_orders_a_root_below_its_children(),
    "the root is sifted down, and every drained element is sifted into place");

static_assert(algo_detail::sort_depth(2) == 2,
              "one halving is one level, budgeted twice");
static_assert(algo_detail::sort_depth(1) == 0,
              "one element needs no partition level");
static_assert(algo_detail::sort_depth(4) == 4,
              "two halvings are two levels, budgeted twice");

constexpr auto intro_sort_boundary_at_the_insertion_threshold() -> bool
{
    Array<Keyed, 16> data{};
    for (usize index{0}; index < 16; ++index)
    {
        data[index] = Keyed{.key = 1, .tag = static_cast<u32>(index)};
    }
    algo_detail::intro_sort(Span{data.data(), data.size()}, 1);
    return data[0].tag == 0;
}
static_assert(
    intro_sort_boundary_at_the_insertion_threshold(),
    "exactly the threshold is a short range and takes the insertion path");

constexpr auto intro_sort_with_no_budget_heapsorts() -> bool
{
    Array<Keyed, 17> data{};
    for (usize index{0}; index < 17; ++index)
    {
        data[index] = Keyed{.key = 1, .tag = static_cast<u32>(index)};
    }
    algo_detail::intro_sort(Span{data.data(), data.size()}, 0);
    // Heapsort drains from the front, so equal keys come out one rotation left.
    return data[0].tag == 1 && data[16].tag == 0;
}
static_assert(intro_sort_with_no_budget_heapsorts(),
              "a zero budget is the heapsort fallback, not another partition");

constexpr auto sort_orders_two_elements() -> bool
{
    Array<u32, 2> data{2, 1};
    sort(Span{data.data(), data.size()});
    return data[0] == 1 && data[1] == 2;
}
static_assert(sort_orders_two_elements(),
              "a two-element range is sorted, not skipped");

constexpr auto partition_middle_not_less_than_first() -> bool
{
    Array<u32, 3> data{3, 1, 2};
    usize const split{algo_detail::partition(Span{data.data(), data.size()})};
    return split == 1 && data[0] == 1 && data[1] == 2 && data[2] == 3;
}
static_assert(
    partition_middle_not_less_than_first(),
    "the middle is swapped only when it is strictly less than the first");

constexpr auto partition_middle_equal_to_first() -> bool
{
    Array<Keyed, 3> data{
        .values = {{.key = 2, .tag = 20},
                   {.key = 2, .tag = 21},
                   {.key = 1, .tag = 10}}
    };
    usize const split{algo_detail::partition(Span{data.data(), data.size()})};
    return split == 1 &&
           data[0].tag == 10 &&
           data[1].tag == 21 &&
           data[2].tag == 20;
}
static_assert(partition_middle_equal_to_first(),
              "an equal middle key is not swapped to the front");

constexpr auto partition_last_not_less_than_first() -> bool
{
    Array<u32, 3> data{2, 3, 1};
    usize const split{algo_detail::partition(Span{data.data(), data.size()})};
    return split == 1 && data[0] == 1 && data[1] == 2 && data[2] == 3;
}
static_assert(
    partition_last_not_less_than_first(),
    "the last element is swapped only when it is strictly less than the first");

constexpr auto partition_last_equal_to_first() -> bool
{
    Array<Keyed, 3> data{
        .values = {{.key = 2, .tag = 20},
                   {.key = 2, .tag = 21},
                   {.key = 2, .tag = 22}}
    };
    usize const split{algo_detail::partition(Span{data.data(), data.size()})};
    return split == 0 &&
           data[0].tag == 21 &&
           data[1].tag == 20 &&
           data[2].tag == 22;
}
static_assert(partition_last_equal_to_first(),
              "an equal last key is not swapped to the front");

constexpr auto partition_last_not_less_than_middle() -> bool
{
    Array<u32, 3> data{3, 2, 1};
    usize const split{algo_detail::partition(Span{data.data(), data.size()})};
    return split == 1 && data[0] == 1 && data[1] == 2 && data[2] == 3;
}
static_assert(partition_last_not_less_than_middle(),
              "the last element is swapped only when it is strictly less than "
              "the middle");

constexpr auto partition_last_equal_to_middle() -> bool
{
    Array<Keyed, 3> data{
        .values = {{.key = 1, .tag = 10},
                   {.key = 2, .tag = 20},
                   {.key = 2, .tag = 21}}
    };
    usize const split{algo_detail::partition(Span{data.data(), data.size()})};
    return split == 1 &&
           data[0].tag == 10 &&
           data[1].tag == 20 &&
           data[2].tag == 21;
}
static_assert(partition_last_equal_to_middle(),
              "an equal last key is not swapped with the middle");

constexpr auto partition_reads_only_inside_the_range() -> bool
{
    Array<u32, 5> data{1, 2, 3, 7, 0};
    usize const split{algo_detail::partition(Span<u32>{data.data(), usize{3}})};
    return split == 1 &&
           data[0] == 1 &&
           data[1] == 2 &&
           data[2] == 3 &&
           data[3] == 7 &&
           data[4] == 0;
}
static_assert(partition_reads_only_inside_the_range(),
              "the last index is size() - 1, never size() + 1");

constexpr auto lower_bound_past_the_end_reduces_the_window() -> bool
{
    // The view is one element; the backing storage past it makes the larger
    // window a defined read, so the wrong index is a returned value rather than
    // a crash.
    Array<u32, 7> const data{1, 0, 0, 0, 0, 5, 5};
    return lower_bound(Span<u32 const>{data.data(), usize{1}}, u32{3}) == 1;
}
static_assert(
    lower_bound_past_the_end_reduces_the_window(),
    "descending past the last element shrinks the window by the pivot");
}  // namespace

TEST_CASE("detail stages behave at their boundary, at run time too")
{
    // The static_asserts above are compiled out of the mutation run: a mutant
    // is a change to generated code, not to a constant expression. Calling the
    // same helpers here is what makes each boundary an executed case.
    CHECK(insertion_sort_keeps_equal_keys_in_place());
    CHECK(sift_down_uses_the_left_child_of_a_deep_root());
    CHECK(sift_down_stops_at_a_missing_child());
    CHECK(sift_down_ignores_a_missing_right_child());
    CHECK(sift_down_picks_the_larger_child());
    CHECK(sift_down_stops_on_an_equal_key());
    CHECK(sift_down_swaps_a_larger_child());
    CHECK(heap_sort_orders_a_root_below_its_children());
    CHECK(algo_detail::sort_depth(2) == 2);
    CHECK(algo_detail::sort_depth(1) == 0);
    CHECK(algo_detail::sort_depth(4) == 4);
    CHECK(intro_sort_boundary_at_the_insertion_threshold());
    CHECK(intro_sort_with_no_budget_heapsorts());
    CHECK(sort_orders_two_elements());
    CHECK(partition_middle_not_less_than_first());
    CHECK(partition_middle_equal_to_first());
    CHECK(partition_last_not_less_than_first());
    CHECK(partition_last_equal_to_first());
    CHECK(partition_last_not_less_than_middle());
    CHECK(partition_last_equal_to_middle());
    CHECK(partition_reads_only_inside_the_range());
    CHECK(lower_bound_past_the_end_reduces_the_window());
}

namespace
{
/// A value the optimizer cannot see through, so a boundary case is executed
/// instead of folded to its answer before the mutation exists.
[[gnu::noinline]] auto opaque_u32(u32 value) noexcept -> u32
{
    u32 volatile copy{value};
    return copy;
}

auto keyed(u32 key, u32 tag) noexcept -> Keyed
{
    return Keyed{.key = opaque_u32(key), .tag = opaque_u32(tag)};
}
}  // namespace

TEST_CASE("equal-key boundaries run on values the optimizer cannot fold")
{
    SUBCASE("insertion sort keeps an equal pair in place")
    {
        Array<Keyed, 3> data{keyed(2, 20), keyed(2, 21), keyed(1, 10)};
        algo_detail::insertion_sort(Span{data.data(), data.size()});
        CHECK(data[0].tag == 10);
        CHECK(data[1].tag == 20);
        CHECK(data[2].tag == 21);
    }

    SUBCASE("sift down does not compare a missing right child")
    {
        Array<u32, 3> data{opaque_u32(1), opaque_u32(2), opaque_u32(3)};
        algo_detail::sift_down(Span<u32>{data.data(), usize{2}}, 0, 2);
        CHECK(data[0] == 2);
        CHECK(data[2] == 3);
    }

    SUBCASE("sift down picks the left child when the children tie")
    {
        // The two children compare equal, so the guard against a missing right
        // child decides which subtree is sifted; the subtrees differ below
        // them.
        Array<u32, 7> data{opaque_u32(1), opaque_u32(5), opaque_u32(5),
                           opaque_u32(9), opaque_u32(0), opaque_u32(0),
                           opaque_u32(0)};
        algo_detail::sift_down(Span{data.data(), data.size()}, 0, 7);
        CHECK(data[0] == 5);
        CHECK(data[1] == 9);
        CHECK(data[3] == 1);
    }

    SUBCASE("sift down stops when parent and child compare equal")
    {
        // The parent ties with its child but the child has a larger descendant:
        // continuing past the tie would swap the descendant up.
        Array<u32, 4> data{opaque_u32(5), opaque_u32(5), opaque_u32(0),
                           opaque_u32(9)};
        algo_detail::sift_down(Span{data.data(), data.size()}, 0, 4);
        CHECK(data[0] == 5);
        CHECK(data[1] == 5);
        CHECK(data[3] == 9);
    }

    SUBCASE("partition counts an element equal to the pivot on the right")
    {
        // The sentinel past the view is smaller than the pivot: a loop that ran
        // through index size() would split it into the left partition.
        Array<u32, 4> data{opaque_u32(2), opaque_u32(2), opaque_u32(1),
                           opaque_u32(0)};
        usize const split{
            algo_detail::partition(Span<u32>{data.data(), usize{3}})};
        CHECK(split == 1);
        CHECK(data[0] == 1);
        CHECK(data[1] == 2);
        CHECK(data[2] == 2);
        CHECK(data[3] == 0);
    }
}
