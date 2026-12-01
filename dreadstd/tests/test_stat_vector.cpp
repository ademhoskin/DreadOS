// Tests for dreadstd::core::stat_vector -- a fixed-capacity vector with a
// runtime length.
//
// Most of what this type promises is a compile-time fact: the storage is
// exactly `N` elements plus a length, the type is trivially copyable, and
// `push`, `pop_back`, `clear` and range-`for` are all `constexpr`. Those are
// `static_assert`s. The one trapping precondition -- `pop_back` on an empty
// vector -- kills the process, so a forked child reports it from outside with
// the shared death helper.

#include <dreadstd/core/stat_vector.hpp>
#include <dreadstd/core/widths.hpp>

#include <type_traits>

#include "death.hpp"
#include <doctest/doctest.h>

using dreadstd::core::StatVector;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreadstd::core::usize;
using dreadstd::core::VectorError;

namespace
{
/// A multi-word element: `T` is any trivially copyable type, not only a scalar.
struct Packet
{
    u32 id;
    u32 flags;
};

/// A namespace-scope vector with no initializer function: the type is
/// constinit-able because its default constructor is a constant expression and
/// its storage is value-initialized by the member initializer.
constinit StatVector<u32, 4> GLOBAL{};

constexpr StatVector<u32, 4> EMPTY{};

/// Range-`for` over the live elements, in a constant expression. Takes a
/// reference to const, so it exercises `begin() const` / `end() const`.
constexpr auto sum(StatVector<u32, 4> const& values) -> u32
{
    u32 total{0};
    for (u32 const value : values)
    {
        total += value;
    }
    return total;
}

/// @return how many of `count` pushes succeeded
constexpr auto push_counted(StatVector<u32, 4>& values, u32 count) -> usize
{
    usize stored{0};
    for (u32 i{0}; i < count; ++i)
    {
        if (!values.push(i).has_value())
        {
            break;
        }
        ++stored;
    }
    return stored;
}

constexpr auto make_two() -> StatVector<u32, 4>
{
    StatVector<u32, 4> values;
    (void)values.push(10);
    (void)values.push(20);
    return values;
}

constexpr StatVector<u32, 4> TWO{make_two()};
}  // namespace

// ---------------------------------------------------------------------------
// Layout and triviality
// ---------------------------------------------------------------------------

static_assert(
    sizeof(StatVector<u8, 16>) == 16 + sizeof(usize),
    "a vector is its storage plus one length, with no slack in between");
static_assert(sizeof(StatVector<u32, 8>) == 8 * sizeof(u32) + sizeof(usize),
              "the element size does not change the shape");
static_assert(sizeof(StatVector<u64, 1>) == 2 * sizeof(usize),
              "one double word plus the length is two words");
static_assert(alignof(StatVector<u8, 16>) == alignof(usize),
              "the length decides the alignment, not the elements");
static_assert(std::is_trivially_copyable_v<StatVector<u32, 4>>,
              "a copy is a byte copy");
static_assert(std::is_trivially_destructible_v<StatVector<u32, 4>>,
              "no destructor work");
static_assert(std::is_trivially_copyable_v<StatVector<Packet, 2>>,
              "including a multi-word T");
static_assert(std::is_default_constructible_v<StatVector<u32, 4>>,
              "an empty vector is free");

// ---------------------------------------------------------------------------
// Default state, in a constant expression
// ---------------------------------------------------------------------------

static_assert(EMPTY.size() == 0, "a default vector holds nothing");
static_assert(EMPTY.empty(), "empty() agrees with size() == 0");
static_assert(!EMPTY.full(), "an empty vector is not full");
static_assert(EMPTY.capacity() == 4, "capacity() is N");
static_assert(StatVector<u64, 1>{}.capacity() == 1, "capacity() 1 is legal");
static_assert(EMPTY.data() != nullptr,
              "the storage exists even when nothing is live");
static_assert(EMPTY.begin() == EMPTY.end(),
              "an empty vector iterates over nothing");
static_assert(sum(EMPTY) == 0,
              "range-for over an empty vector contributes nothing");

// ---------------------------------------------------------------------------
// push: on the boundary is legal, past it is Result::err
// ---------------------------------------------------------------------------

static_assert(TWO.size() == 2, "two pushes make a size of two");
static_assert(!TWO.empty() && !TWO.full(),
              "two of four is neither empty nor full");
static_assert(TWO[0] == 10, "elements are appended in order");
static_assert(TWO[1] == 20, "the last push is the last element");
static_assert(sum(TWO) == 30, "range-for visits exactly the live prefix");
static_assert(TWO.data()[1] == 20,
              "data() addresses the same storage as operator[]");
static_assert(TWO.data() + TWO.size() == TWO.end(), "end() is data() + size()");

constexpr auto push_to_capacity_works() -> bool
{
    StatVector<u32, 4> values;
    usize const stored{push_counted(values, 4)};
    return stored == 4 && values.size() == 4 && values.full() && values[3] == 3;
}
static_assert(push_to_capacity_works(), "push on the last free slot succeeds");

constexpr auto push_past_capacity_fails() -> bool
{
    StatVector<u32, 4> values;
    (void)push_counted(values, 4);
    auto const rejected{values.push(99)};
    return !rejected.has_value() &&
           rejected.error() == VectorError::Full &&
           values.size() == 4 &&
           values[3] == 3;
}
static_assert(push_past_capacity_fails(),
              "a push at capacity reports Full and does not change the length "
              "or the elements");

constexpr auto push_accepted_returns_value_arm() -> bool
{
    StatVector<u32, 1> values;
    return values.push(5).has_value() && values.size() == 1;
}
static_assert(push_accepted_returns_value_arm(),
              "a push that fits reports success");

// ---------------------------------------------------------------------------
// pop_back
// ---------------------------------------------------------------------------

constexpr auto pop_returns_last_and_shrinks() -> bool
{
    StatVector<u32, 4> values{make_two()};
    auto const last{values.pop_back()};
    return last == 20 &&
           values.size() == 1 &&
           values[0] == 10 &&
           !values.full();
}
static_assert(pop_returns_last_and_shrinks(),
              "pop_back returns the last live element");

constexpr auto pop_all_the_way_down() -> bool
{
    StatVector<u32, 1> values;
    (void)values.push(7);
    auto const only{values.pop_back()};
    return only == 7 && values.empty() && values.begin() == values.end();
}
static_assert(pop_all_the_way_down(),
              "popping the last element leaves an empty vector");

constexpr auto pop_then_push_reuses_the_slot() -> bool
{
    StatVector<u32, 2> values;
    (void)values.push(1);
    (void)values.push(2);
    (void)values.pop_back();
    (void)values.push(3);
    return values.size() == 2 && values[0] == 1 && values[1] == 3;
}
static_assert(pop_then_push_reuses_the_slot(),
              "a freed slot is writable again");

// ---------------------------------------------------------------------------
// clear
// ---------------------------------------------------------------------------

constexpr auto clear_makes_empty() -> bool
{
    StatVector<u32, 4> values{make_two()};
    values.clear();
    bool const emptied{
        values.empty() && values.begin() == values.end() && !values.full()};
    (void)values.push(8);
    return emptied && values.size() == 1 && values[0] == 8;
}
static_assert(clear_makes_empty(),
              "clear drops every element and leaves the storage usable");

// ---------------------------------------------------------------------------
// operator[]: writes go through, const reads do not
// ---------------------------------------------------------------------------

constexpr auto write_through_index() -> bool
{
    StatVector<u32, 3> values;
    (void)values.push(1);
    values[0] = 42;
    return values[0] == 42;
}
static_assert(write_through_index(), "operator[] is a mutable reference");

constexpr auto overload_types() -> bool
{
    StatVector<u32, 4> mutable_values;
    static_assert(std::is_same_v<decltype(mutable_values.data()), u32*>);
    static_assert(std::is_same_v<decltype(mutable_values.begin()), u32*>);
    static_assert(std::is_same_v<decltype(mutable_values.end()), u32*>);
    static_assert(std::is_same_v<decltype(mutable_values[0]), u32&>);
    static_assert(std::is_same_v<decltype(EMPTY.data()), u32 const*>);
    static_assert(std::is_same_v<decltype(EMPTY.begin()), u32 const*>);
    static_assert(std::is_same_v<decltype(EMPTY.end()), u32 const*>);
    static_assert(std::is_same_v<decltype(EMPTY[0]), u32 const&>);
    return true;
}
static_assert(overload_types(),
              "the const overloads hand out pointers and references to const");

// ---------------------------------------------------------------------------
// A copy is independent
// ---------------------------------------------------------------------------

constexpr auto copies_are_independent() -> bool
{
    StatVector<u32, 4> original{make_two()};
    StatVector<u32, 4> copy{original};
    (void)copy.push(30);
    (void)original.pop_back();
    return original.size() == 1 && copy.size() == 3 && copy[2] == 30;
}
static_assert(copies_are_independent(),
              "a byte copy shares nothing with its source");

// ---------------------------------------------------------------------------
// Runtime: a multi-word element, and the trapping precondition
// ---------------------------------------------------------------------------

TEST_CASE("a constinit namespace-scope vector starts empty with no initializer "
          "function")
{
    // The static storage is the point: `constinit` on a type with a trivial
    // destructor emits no `.init_array` entry and no exit-time registration, so
    // a kernel can hold one before any constructor runs.
    CHECK(GLOBAL.empty());
    CHECK(GLOBAL.capacity() == 4);
}

TEST_CASE("a stat_vector of aggregates stores and returns whole elements")
{
    StatVector<Packet, 2> packets;
    CHECK(packets.push(Packet{.id = 1, .flags = 0x10u}).has_value());
    CHECK(packets.push(Packet{.id = 2, .flags = 0x20u}).has_value());
    CHECK(packets.full());

    auto const rejected{packets.push(Packet{.id = 3, .flags = 0x30u})};
    REQUIRE_FALSE(rejected.has_value());
    CHECK(rejected.error() == VectorError::Full);

    REQUIRE(packets.size() == 2);
    CHECK(packets[0].id == 1);
    CHECK(packets[1].flags == 0x20u);

    auto const last{packets.pop_back()};
    CHECK(last.id == 2);
    CHECK(last.flags == 0x20u);
    CHECK(packets.size() == 1);
}

TEST_CASE("push and pop over a full cycle leave the vector empty")
{
    StatVector<u8, 8> bytes;
    for (u8 i{0}; i < 8; ++i)
    {
        CHECK(bytes.push(i).has_value());
    }
    CHECK(bytes.full());

    for (u8 i{8}; i > 0; --i)
    {
        CHECK(bytes.pop_back() == static_cast<u8>(i - 1));
    }
    CHECK(bytes.empty());
}

TEST_CASE("pop_back on an empty vector traps")
{
    // An unchecked pop would compute m_length - 1 on a zero length, which wraps
    // usize to a huge live length -- every later operator[] then writes out of
    // bounds. The trap is the guard against that, and it cannot be observed
    // in-process.
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            StatVector<u32, 4> values;
            (void)values.pop_back();
        }));
}

TEST_CASE("pop_back with one live element does not trap")
{
    CHECK_FALSE(dreadstd_test::dies_by_signal(
        []() -> void
        {
            StatVector<u32, 4> values;
            (void)values.push(7);
            (void)values.pop_back();
        }));
}
