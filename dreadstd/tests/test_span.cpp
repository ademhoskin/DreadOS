// Tests for dreadstd::core::Span -- a non-owning view over contiguous memory.
//
// The interesting properties are compile-time facts: the view is two words, it
// is trivially copyable, and slicing is `constexpr`. Those are
// `static_assert`s. The two trapping preconditions are the exception: a trap
// kills the process, so the child reports that from outside with the shared
// fork helper.

#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

#include <type_traits>

#include "death.hpp"
#include <doctest/doctest.h>

using dreadstd::core::Span;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::usize;

namespace
{
constexpr u32 NUMBERS[]{10, 20, 30, 40, 50};
constexpr u32 CONST_NUMBERS[]{1, 2, 3};

/// A range-for over a span, evaluated in a constant expression.
constexpr auto sum(Span<u32 const> view) -> u32
{
    u32 total{0};
    for (u32 value : view)
    {
        total += value;
    }
    return total;
}
}  // namespace

namespace
{
/// A non-const view, so `Span<u32>` itself is exercised in a constant
/// expression.
constexpr auto mutable_view_works() -> bool
{
    u32 data[]{1, 2, 3};
    Span<u32> view{data};
    view[0] = 9;
    return view.size() == 3 &&
           view[0] == 9 &&
           std::is_same_v<decltype(view), Span<u32>>;
}
}  // namespace

static_assert(mutable_view_works(),
              "a non-const array views as Span<T> and is writable");

// ---------------------------------------------------------------------------
// Layout and triviality
// ---------------------------------------------------------------------------

static_assert(sizeof(Span<u32>) == 2 * sizeof(u32*),
              "a span is exactly two words");
static_assert(sizeof(Span<u32 const>) == 2 * sizeof(u32*),
              "const does not add storage");
static_assert(sizeof(Span<u64>) == 2 * sizeof(u64*),
              "the element size does not change it");
static_assert(alignof(Span<u32>) == alignof(u32*), "a span is pointer-aligned");
static_assert(std::is_trivially_copyable_v<Span<u32>>,
              "a span can be copied as bytes");
static_assert(std::is_trivially_copyable_v<Span<u32 const>>,
              "including a const view");
static_assert(std::is_trivially_destructible_v<Span<u32>>,
              "no destructor work");
static_assert(std::is_default_constructible_v<Span<u32>>,
              "a default span is empty");

// ---------------------------------------------------------------------------
// Sizes 0 through N
// ---------------------------------------------------------------------------

static_assert(Span<u32>{}.size() == 0, "the default view is empty");
static_assert(Span<u32>{}.size_bytes() == 0, "and has no bytes");
static_assert(Span<u32>{}.empty(), "empty() agrees with size() == 0");
static_assert(Span<u32>{}.data() == nullptr,
              "the default view has no data pointer");

static_assert(Span{NUMBERS, usize{0}}.size() == 0, "size 0");
static_assert(Span{NUMBERS, usize{0}}.empty(), "size 0 is empty");
static_assert(Span{NUMBERS, usize{1}}.size() == 1, "size 1");
static_assert(Span{NUMBERS, usize{2}}.size() == 2, "size 2");
static_assert(Span{NUMBERS, usize{3}}.size() == 3, "size 3");
static_assert(Span{NUMBERS, usize{4}}.size() == 4, "size 4");
static_assert(Span{NUMBERS, usize{5}}.size() == 5, "size 5");
static_assert(Span{NUMBERS, usize{5}}.size_bytes() == 5 * sizeof(u32),
              "size_bytes scales by sizeof(T)");
static_assert(!Span{NUMBERS, usize{5}}.empty(),
              "a non-empty view is not empty");

// ---------------------------------------------------------------------------
// Construction from a pointer and a count, and from an array
// ---------------------------------------------------------------------------

static_assert(Span{NUMBERS, usize{5}}.data() == NUMBERS,
              "the view starts at the pointer");
static_assert(Span{NUMBERS, usize{5}}[0] == 10, "the first element");
static_assert(Span{NUMBERS, usize{5}}[4] == 50, "the last element");

constexpr Span<u32 const> FROM_ARRAY{NUMBERS};
static_assert(FROM_ARRAY.size() == 5,
              "the array constructor counts the elements");
static_assert(FROM_ARRAY.data() == NUMBERS, "and views the same storage");
static_assert(FROM_ARRAY[2] == 30,
              "elements are indexed from the array's first");

// ---------------------------------------------------------------------------
// first: on the boundary is legal
// ---------------------------------------------------------------------------

constexpr Span<u32 const> ALL{NUMBERS};

static_assert(ALL.first(0).empty(), "first(0) is empty");
static_assert(ALL.first(1).size() == 1, "first(1)");
static_assert(ALL.first(3).size() == 3, "first(3)");
static_assert(ALL.first(5).size() == 5, "first(size()) is the whole view");
static_assert(ALL.first(5).data() == ALL.data(),
              "first(size()) keeps the start");
static_assert(ALL.first(1).data() == ALL.data(), "first(n) keeps the start");
static_assert(ALL.first(3)[2] == 30, "first(n) indexes the prefix");

// ---------------------------------------------------------------------------
// subspan: on the boundary is legal
// ---------------------------------------------------------------------------

static_assert(ALL.subspan(0, 0).empty(), "subspan(0, 0) is empty");
static_assert(ALL.subspan(0, 5).size() == 5,
              "subspan(0, size()) is the whole view");
static_assert(ALL.subspan(2, 3).size() == 3, "subspan in the middle");
static_assert(ALL.subspan(2, 3).data() == NUMBERS + 2,
              "subspan advances the pointer");
static_assert(ALL.subspan(2, 3)[0] == 30, "and rebases the index");
static_assert(ALL.subspan(5, 0).empty(),
              "subspan(size(), 0) is the empty tail");
static_assert(ALL.subspan(5, 0).data() == ALL.end(),
              "the empty tail is at end()");
static_assert(ALL.subspan(1, 4).size() == 4, "subspan to the end");

// ---------------------------------------------------------------------------
// Range-for, in a constant expression
// ---------------------------------------------------------------------------

static_assert(sum(Span<u32 const>{NUMBERS}) == 150,
              "range-for visits every element");
static_assert(sum(Span<u32 const>{NUMBERS}.first(2)) == 30,
              "and follows a prefix");
static_assert(sum(Span<u32 const>{NUMBERS}.subspan(1, 3)) == 90,
              "and a middle slice");
static_assert(sum(Span<u32 const>{}) == 0,
              "an empty range contributes nothing");

constexpr auto count_with_range_for() -> usize
{
    usize n{0};
    for (u32 const value : Span<u32 const>{NUMBERS})
    {
        if (value > 20)
        {
            ++n;
        }
    }
    return n;
}
static_assert(count_with_range_for() == 3,
              "range-for is usable in a constexpr loop");

// ---------------------------------------------------------------------------
// Span<u32 const>
// ---------------------------------------------------------------------------

static_assert(Span<u32 const>{CONST_NUMBERS}.size() == 3,
              "a const array is viewable");
static_assert(Span<u32 const>{CONST_NUMBERS}[1] == 2,
              "reading through the const view");
static_assert(std::is_same_v<decltype(Span<u32 const>{}.data()), u32 const*>,
              "data() yields a pointer to const");
static_assert(
    std::is_same_v<decltype(Span<u32 const>{CONST_NUMBERS}[0]), u32 const&>,
    "operator[] yields a reference to const");
static_assert(Span<u32 const>{CONST_NUMBERS}.first(2).size() == 2,
              "first keeps the const");
static_assert(Span<u32 const>{CONST_NUMBERS}.subspan(1, 2)[0] == 2,
              "subspan keeps the const");

// A non-const array converts to a const view, not the other way round.
static_assert(std::is_constructible_v<Span<u32 const>, u32*, usize>,
              "adding const is allowed");
static_assert(!std::is_constructible_v<Span<u32>, u32 const*, usize>,
              "removing const is not");

// ---------------------------------------------------------------------------
// Deduction guides
// ---------------------------------------------------------------------------

constexpr auto DEDUCED_ARRAY{Span{NUMBERS}};
static_assert(
    std::is_same_v<std::remove_cv_t<decltype(DEDUCED_ARRAY)>, Span<u32 const>>,
    "Span{array} deduces Span<T const> for a const array");
static_assert(DEDUCED_ARRAY.size() == 5, "and counts the array");

constexpr auto DEDUCED_CONST_ARRAY{Span{CONST_NUMBERS}};
static_assert(std::is_same_v<std::remove_cv_t<decltype(DEDUCED_CONST_ARRAY)>,
                             Span<u32 const>>,
              "Span{const array} deduces Span<T const>");

constexpr auto DEDUCED_POINTER{
    Span{NUMBERS, usize{5}}
};
static_assert(std::is_same_v<std::remove_cv_t<decltype(DEDUCED_POINTER)>,
                             Span<u32 const>>,
              "Span{pointer, count} deduces Span<T const> for a const pointer");
static_assert(DEDUCED_POINTER.size() == 5, "and carries the count");

// ---------------------------------------------------------------------------
// Runtime: the trapping preconditions
// ---------------------------------------------------------------------------

TEST_CASE("first past the end traps")
{
    // first(size() + 1) would produce a view of memory the buffer does not own.
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            auto const view{
                Span{NUMBERS, usize{5}}
            };
            (void)view.first(usize{6});
        }));
}

TEST_CASE("subspan past the end traps")
{
    // offset + count > size(): the view would run off the end.
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            auto const view{
                Span{NUMBERS, usize{5}}
            };
            (void)view.subspan(usize{4}, usize{2});
        }));
}

TEST_CASE("subspan with offset past the end traps")
{
    // offset > size() would make data() + offset itself invalid.
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            auto const view{
                Span{NUMBERS, usize{5}}
            };
            (void)view.subspan(usize{6}, usize{0});
        }));
}

TEST_CASE("slicing exactly to the boundary does not trap")
{
    CHECK_FALSE(dreadstd_test::dies_by_signal(
        []() -> void
        {
            auto const view{
                Span{NUMBERS, usize{5}}
            };
            (void)view.first(usize{5});
            (void)view.subspan(usize{5}, usize{0});
            (void)view.subspan(usize{0}, usize{5});
        }));
}
