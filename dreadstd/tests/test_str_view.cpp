// Tests for dreadstd::core::StrView and dreadstd::core::String -- a non-owning
// byte view and a fixed-capacity string.
//
// Written from the headers' contracts, not from their implementations: every
// case below is a sentence from the @file block or a member's @post, turned
// into an assertion. Almost all of it is a compile-time fact -- both types are
// `constexpr`, two words for the view, trivially copyable for the string -- so
// almost all of it is a `static_assert`. The trapping preconditions kill the
// process, so a forked child reports those from outside with the shared death
// helper.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/str_view.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>

#include <utility>

#include "death.hpp"
#include <doctest/doctest.h>

using dreadstd::core::Array;
using dreadstd::core::detail::is_default_constructible_v;
using dreadstd::core::detail::is_same_v;
using dreadstd::core::detail::is_trivially_copyable_v;
using dreadstd::core::isize;
using dreadstd::core::Result;
using dreadstd::core::String;
using dreadstd::core::StringError;
using dreadstd::core::StrView;
using dreadstd::core::StrViewError;
using dreadstd::core::u8;
using dreadstd::core::Unit;
using dreadstd::core::usize;

namespace
{
using std::declval;

/// Three bytes with no terminator: a view is a pointer and a count, and the
/// array's extra byte is not part of the view.
constexpr char ABC[]{"abc"};

/// A byte sequence that ends in the middle of nothing: the NUL is a byte like
/// any other, which is the whole point of "bytes, not characters".
constexpr Array<char, 3> WITH_EMBEDDED_NUL{'a', '\0', 'b'};

/// Detects whether `StrView` is constructible from a type, without naming a
/// constructor.
template<typename T>
concept Viewable = requires(T text) { StrView{text}; };

/// The high bit set in a `char`, whose signedness this target chooses. Compared
/// as a byte it is 0x80, which is greater than 0x01; compared as a signed
/// `char` it would be negative and sort before.
constexpr char HIGH_BYTE{static_cast<char>(0x80)};
constexpr char LOW_BYTE{char{0x01}};

constexpr StrView VIEW_ABC{ABC, usize{3}};

/// `substr`, `first` and `last` all in one constant expression, so the whole
/// slicing surface is checked at compile time.
constexpr auto slicing_works() -> bool
{
    StrView const view{VIEW_ABC};
    return view.substr(usize{1}, usize{2}) == StrView{"bc", usize{2}} &&
           view.first(usize{2}) == StrView{"ab", usize{2}} &&
           view.last(usize{2}) == StrView{"bc", usize{2}} &&
           view.substr(usize{3}, usize{0}).empty() &&
           view.first(usize{0}).empty() &&
           view.last(usize{0}).empty();
}
static_assert(slicing_works(),
              "slice of the front, back and a sub-range, all constexpr");

/// `String<N>`'s write surface in a constant expression.
constexpr auto string_writes_work() -> bool
{
    String<4> text{};
    if (!text.push_back('a').has_value())
    {
        return false;
    }
    if (!text.append(StrView{"bc", usize{2}}).has_value())
    {
        return false;
    }
    return text.view() == StrView{"abc", usize{3}};
}
static_assert(string_writes_work(),
              "push_back then append, and the view reports both");
}  // namespace

// ---------------------------------------------------------------------------
// Layout and triviality
// ---------------------------------------------------------------------------

static_assert(sizeof(StrView) == 2 * sizeof(usize),
              "a view is exactly two words");
static_assert(alignof(StrView) == alignof(usize), "a view is word-aligned");
static_assert(is_trivially_copyable_v<StrView>,
              "a view can be copied as bytes");
static_assert(is_default_constructible_v<StrView>, "an empty view is a value");

// `String<N>` is its storage plus the length word.
static_assert(sizeof(String<16>) == 16 + sizeof(usize),
              "the bytes and the length, and nothing else");
static_assert(alignof(String<16>) == alignof(usize),
              "the length word sets the alignment");
static_assert(is_trivially_copyable_v<String<16>>,
              "no destructor, so a copy is a byte copy");
static_assert(is_default_constructible_v<String<16>>,
              "a zeroed string, which is what `c_str()` needs");

// ---------------------------------------------------------------------------
// Construction and the empty view
// ---------------------------------------------------------------------------

static_assert(StrView{}.empty(), "a default-constructed view is empty");
static_assert(StrView{}.size() == usize{0});
static_assert(StrView{}.data() == nullptr, "and has no pointer");

static_assert(!VIEW_ABC.empty());
static_assert(VIEW_ABC.size() == usize{3});
static_assert(VIEW_ABC.data() == ABC,
              "the view keeps the pointer it was given");
static_assert(VIEW_ABC[usize{0}] == 'a', "operator[] is the byte at the index");
static_assert(VIEW_ABC[usize{2}] == 'c');
static_assert(
    is_same_v<decltype(declval<StrView const>()[usize{0}]), u8>,
    "operator[] reads a byte as u8, whatever the target's char signedness");

// ---------------------------------------------------------------------------
// Bytes, not characters
// ---------------------------------------------------------------------------

// An embedded NUL is a byte: it is counted, indexable, and found by `find`.
// Only `c_str()` gives it a meaning.
constexpr StrView WITH_NUL{WITH_EMBEDDED_NUL.data(), usize{3}};
static_assert(WITH_NUL.size() == usize{3}, "the NUL is one of the three bytes");
static_assert(!WITH_NUL.empty());
static_assert(WITH_NUL[usize{1}] == '\0');
static_assert(WITH_NUL.find('\0').value() == usize{1});

// A view needs no terminator: two bytes of a three-byte array, and of a
// literal.
static_assert(StrView{ABC, usize{2}} == StrView{"ab", usize{2}},
              "the view is the count, not the array");
static_assert(
    StrView{"ab", usize{2}}.size() == usize{2},
    "a literal's terminator is not part of the view unless the count says so");

// A zero count is the empty view, whatever the pointer: the count is the
// length.
static_assert(StrView{ABC, usize{0}}.empty());
static_assert(StrView{ABC, usize{0}}.size() == usize{0});

// ---------------------------------------------------------------------------
// The array constructor: a literal, without its terminator
// ---------------------------------------------------------------------------

static_assert(StrView{"abc"}.size() == usize{3},
              "a literal's terminator is dropped");
static_assert(StrView{"abc"} == VIEW_ABC, "and the view is the three bytes");
static_assert(StrView{ABC}.data() == ABC, "with the array's own storage");
static_assert(StrView{""}.empty(), "an empty literal is the empty view");
static_assert(StrView{ABC}.size() == usize{3},
              "an array of characters, terminator dropped");
static_assert(StrView{ABC}[usize{2}] == 'c');

// A non-literal array is accepted when it is terminated exactly like a literal:
// the last byte is the terminator, and it is not part of the view.
constexpr char TERMINATED[4]{'a', 'b', 'c', '\0'};
static_assert(StrView{TERMINATED}.size() == usize{3},
              "a terminated array views its three bytes");
static_assert(StrView{TERMINATED} == VIEW_ABC,
              "and holds the same bytes as the literal");

// ---------------------------------------------------------------------------
// Iteration: begin and end read each byte as u8, without a subscript
// ---------------------------------------------------------------------------

static_assert(*VIEW_ABC.begin() == u8{'a'}, "begin reads the first byte as u8");
static_assert(is_same_v<decltype(*VIEW_ABC.begin()), u8>,
              "dereference is a u8 value");
static_assert(VIEW_ABC.end() - VIEW_ABC.begin() == isize{3},
              "end is three bytes past begin");
static_assert(StrView{}.begin() == StrView{}.end(),
              "an empty view begins where it ends");

constexpr auto range_for_works() -> bool
{
    usize count{0};
    u8 last{0};
    for (u8 byte : VIEW_ABC)
    {
        last = byte;
        ++count;
    }
    return count == usize{3} && last == u8{'c'};
}
static_assert(range_for_works(), "range-for visits every byte in order");

constexpr auto empty_range_for_works() -> bool
{
    for (u8 byte : StrView{})
    {
        (void)byte;
        return false;
    }
    return true;
}
static_assert(empty_range_for_works(),
              "range-for over an empty view runs no iteration");

// Iterators carry the view they walk, so identity includes that view: the same
// byte reached from `full` and from a `substr` dereferences alike but does not
// compare equal.
TEST_CASE("iterators from different views need not compare equal")
{
    StrView full{"abcd"};
    StrView tail{full.substr(usize{2}, usize{2})};
    auto it{full.begin()};
    auto tail_it{tail.begin()};
    ++it;
    ++it;
    CHECK(*it == u8{'c'});
    CHECK(*tail_it == u8{'c'});
    CHECK_FALSE(it == tail_it);
    CHECK(it - tail.begin() == isize{2});
    CHECK(it == it);
    CHECK(it - it == isize{0});
}

// A view converts from an array and from another view, and never from a bare
// pointer: that conversion would be a hidden strlen, and refusing it is the
// point.
static_assert(Viewable<char const (&)[4]>);
static_assert(Viewable<StrView>);
static_assert(!Viewable<char const*>, "no constructor from a bare pointer");
static_assert(!Viewable<char*>);
static_assert(!Viewable<String<8>>,
              "String has view(); there is no implicit conversion");

// ---------------------------------------------------------------------------
// Slicing: substr, first, last
// ---------------------------------------------------------------------------

static_assert(VIEW_ABC.substr(usize{0}, usize{3}) == VIEW_ABC,
              "the whole range is the view");
static_assert(VIEW_ABC.substr(usize{1}, usize{1})[usize{0}] == 'b');
static_assert(VIEW_ABC.first(usize{1})[usize{0}] == 'a');
static_assert(VIEW_ABC.last(usize{1})[usize{0}] == 'c');
static_assert(VIEW_ABC.substr(usize{3}, usize{0}) == StrView{},
              "a slice at the end is empty");

// ---------------------------------------------------------------------------
// starts_with
// ---------------------------------------------------------------------------

static_assert(VIEW_ABC.starts_with(StrView{"ab", usize{2}}));
static_assert(VIEW_ABC.starts_with(VIEW_ABC), "a view starts with itself");
static_assert(VIEW_ABC.starts_with(StrView{}),
              "every view starts with the empty view");
static_assert(!VIEW_ABC.starts_with(StrView{"bc", usize{2}}));
static_assert(!VIEW_ABC.starts_with(StrView{"abcd", usize{4}}),
              "a longer prefix cannot match");
static_assert(!StrView{}.starts_with(StrView{"a", usize{1}}),
              "the empty view has no prefix");

// ---------------------------------------------------------------------------
// find: an index or an error, never a sentinel
// ---------------------------------------------------------------------------

static_assert(VIEW_ABC.find('a').has_value());
static_assert(VIEW_ABC.find('a').value() == usize{0});
static_assert(VIEW_ABC.find('c').value() == usize{2});

constexpr StrView REPEATED{"abca", usize{4}};
static_assert(REPEATED.find('a').value() == usize{0},
              "the first occurrence wins");
static_assert(REPEATED.find('z').has_value() == false,
              "a missing byte is an error, not a number");
static_assert(REPEATED.find('z').error() == StrViewError::NotFound);
static_assert(StrView{}.find('a').has_value() == false,
              "nothing is found in the empty view");

// ---------------------------------------------------------------------------
// Comparison: content equality, and byte order
// ---------------------------------------------------------------------------

static_assert(VIEW_ABC == StrView{"abc", usize{3}}, "equality is by content");
static_assert(!(VIEW_ABC == StrView{"abd", usize{3}}));
static_assert(!(VIEW_ABC == StrView{"ab", usize{2}}), "a prefix is not equal");

static_assert(StrView{"abc", usize{3}} < StrView{"abd", usize{3}});
static_assert(StrView{"ab", usize{2}} < StrView{"abc", usize{3}},
              "a prefix sorts first");
static_assert(!(StrView{"abc", usize{3}} < StrView{"ab", usize{2}}));
static_assert(!(VIEW_ABC < StrView{"abc", usize{3}}),
              "a view is not less than itself");
static_assert(StrView{"Z", usize{1}} < StrView{"a", usize{1}},
              "byte order, not locale order");

// `<=`, `>` and `>=` are derived from `==` and `<`, and agree with them on
// equal, prefix and differing views.
static_assert(VIEW_ABC <= StrView{"abc", usize{3}},
              "equal views are less-or-equal");
static_assert(VIEW_ABC <= StrView{"abd", usize{3}},
              "a lesser view is less-or-equal");
static_assert(!(StrView{"abd", usize{3}} <= VIEW_ABC), "a greater view is not");
static_assert(StrView{"ab", usize{2}} <= StrView{"abc", usize{3}},
              "a prefix is less-or-equal");
static_assert(!(StrView{"abc", usize{3}} <= StrView{"ab", usize{2}}),
              "and not in reverse");

static_assert(StrView{"abd", usize{3}} > VIEW_ABC, "a greater view is greater");
static_assert(!(VIEW_ABC > StrView{"abc", usize{3}}),
              "an equal view is not greater");
static_assert(StrView{"abc", usize{3}} > StrView{"ab", usize{2}},
              "a longer view is greater");
static_assert(!(StrView{"ab", usize{2}} > StrView{"abc", usize{3}}),
              "a prefix is not greater");

static_assert(VIEW_ABC >= StrView{"abc", usize{3}},
              "an equal view is greater-or-equal");
static_assert(StrView{"abd", usize{3}} >= VIEW_ABC,
              "a greater view is greater-or-equal");
static_assert(!(VIEW_ABC >= StrView{"abd", usize{3}}), "a lesser view is not");
static_assert(StrView{"abc", usize{3}} >= StrView{"ab", usize{2}},
              "a longer view is");
static_assert(!(StrView{"ab", usize{2}} >= StrView{"abc", usize{3}}),
              "a prefix is not");

// The high-bit case is what "unsigned byte order" buys: as a signed `char`,
// HIGH_BYTE is negative and would sort first.
static_assert(StrView{&LOW_BYTE, usize{1}} < StrView{&HIGH_BYTE, usize{1}},
              "bytes compare as unsigned values");
static_assert(!(StrView{&HIGH_BYTE, usize{1}} < StrView{&LOW_BYTE, usize{1}}));
// And an ordering, not merely a comparison: 0x80 sorts after 0x01 in both
// directions of the pair above, which is the definition of a total order over
// bytes.
static_assert(static_cast<u8>(HIGH_BYTE) == 0x80, "the byte really is 0x80");

// A high-bit byte read through the value API is 0xFF, and `bytes()` aliases the
// same storage. `bytes()` cannot be constant-evaluated -- its pointer comes
// from a `reinterpret_cast` -- so this half is a run-time test.
TEST_CASE("operator[] and bytes() read a high-bit byte as 0xFF")
{
    Array<char, 2> raw{static_cast<char>(0xFF), '\0'};
    StrView const view{raw.data(), raw.size() - 1};
    CHECK(view.operator[](usize{0}) == u8{0xFF});
    CHECK(view.bytes().size() == view.size());
    CHECK(view.bytes()[usize{0}] == u8{0xFF});
}

// The iterator is the constexpr one, and it zero-extends: a `char` of 0xFF is
// the value 0xFF, never -1 widened into a comparison.
TEST_CASE("range-for reads a high-bit byte as 0xFF, not a negative char")
{
    Array<char, 2> raw{static_cast<char>(0xFF), '\0'};
    StrView const view{raw.data(), raw.size() - 1};
    u8 last{0};
    usize count{0};
    for (u8 byte : view)
    {
        last = byte;
        ++count;
    }
    CHECK(count == usize{1});
    CHECK(last == u8{0xFF});
}

// ---------------------------------------------------------------------------
// String<N>: capacity, and the terminator it maintains
// ---------------------------------------------------------------------------

static_assert(String<16>::k_capacity == usize{15},
              "capacity is N - 1: one byte is the terminator");
static_assert(String<1>::k_capacity == usize{0},
              "the smallest storage holds no bytes");
static_assert(String<2>::k_capacity == usize{1});

static_assert(String<16>{}.view().empty(), "a default string is empty");
static_assert(String<16>{}.c_str()[0] == '\0',
              "and terminated before any write");
static_assert(String<16>{}.view().data() != nullptr,
              "the storage is the object, so it has an address");

constexpr auto string_overflow_works() -> bool
{
    String<2> text{};  // one byte of capacity
    if (!text.push_back('a').has_value())
    {
        return false;
    }
    Result<Unit, StringError> const refused{text.push_back('b')};
    return !refused.has_value() &&
           refused.error() == StringError::Full &&
           text.view() == StrView{"a", usize{1}};
}
static_assert(string_overflow_works(),
              "a full push_back reports Full and leaves the string unchanged");

constexpr auto string_append_boundary_works() -> bool
{
    String<4> text{};  // three bytes of capacity
    if (!text.append(StrView{"abc", usize{3}}).has_value())
    {
        return false;
    }
    Result<Unit, StringError> const refused{
        text.append(StrView{"d", usize{1}})};
    return !refused.has_value() &&
           refused.error() == StringError::Full &&
           text.view() == StrView{"abc", usize{3}};
}
static_assert(string_append_boundary_works(),
              "append is all-or-nothing: a refusal writes no prefix");

constexpr auto string_append_empty_works() -> bool
{
    String<2> text{};
    return text.append(StrView{}).has_value() &&
           text.view().empty() &&
           text.c_str()[0] == '\0';
}
static_assert(string_append_empty_works(),
              "appending nothing to an empty string succeeds");

// An embedded NUL is stored like any other byte; `c_str()` is where it ends the
// value.
constexpr auto string_embedded_nul_works() -> bool
{
    String<4> text{};
    if (!text.push_back('a').has_value() ||
        !text.push_back('\0').has_value() ||
        !text.push_back('b').has_value())
    {
        return false;
    }
    return text.view().size() == usize{3} &&
           text.view()[usize{1}] == '\0' &&
           text.c_str()[usize{1}] == '\0' &&
           text.c_str()[usize{2}] == 'b';
}
static_assert(string_embedded_nul_works(),
              "view() reports every stored byte; c_str() is the same buffer");

// Trivially copyable means a copy is independent: writing to one does not touch
// the other, because the bytes are the object.
constexpr auto string_copy_is_independent() -> bool
{
    String<8> original{};
    if (!original.push_back('a').has_value())
    {
        return false;
    }
    String<8> copy{original};
    if (!copy.push_back('b').has_value())
    {
        return false;
    }
    return original.view() == StrView{"a", usize{1}} &&
           copy.view() == StrView{"ab", usize{2}};
}
static_assert(string_copy_is_independent(), "a copy holds its own bytes");

// ---------------------------------------------------------------------------
// The trapping preconditions: a slice wider than the view kills the process
// ---------------------------------------------------------------------------

TEST_CASE("substr past the end traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            StrView const view{VIEW_ABC};
            (void)view.substr(usize{2}, usize{2});
        }));
}

TEST_CASE("substr with a position past the end traps")
{
    // pos > size() makes data() + pos itself invalid, even with a zero count.
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            StrView const view{VIEW_ABC};
            (void)view.substr(usize{4}, usize{0});
        }));
}

TEST_CASE("first and last past the end trap")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            StrView const view{VIEW_ABC};
            (void)view.first(usize{4});
        }));

    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            StrView const view{VIEW_ABC};
            (void)view.last(usize{4});
        }));
}

TEST_CASE("slicing exactly to the boundary does not trap")
{
    CHECK_FALSE(dreadstd_test::dies_by_signal(
        []() -> void
        {
            StrView const view{VIEW_ABC};
            (void)view.substr(usize{3}, usize{0});
            (void)view.substr(usize{0}, usize{3});
            (void)view.first(usize{3});
            (void)view.last(usize{3});
        }));
}

// ---------------------------------------------------------------------------
// The array constructor: a terminator is a precondition, not an assumption
// ---------------------------------------------------------------------------

TEST_CASE("a terminated runtime array is viewed without its terminator")
{
    char text[4]{'a', 'b', 'c', '\0'};
    StrView const view{text};
    CHECK(view.size() == usize{3});
    CHECK(view == StrView{"abc", usize{3}});
}

TEST_CASE("a non-terminated runtime array traps")
{
    // A constexpr array cannot reach this path -- the constructor refuses it at
    // compile time -- so the run-time trap is exercised through an automatic
    // array whose final byte the compiler cannot know is not a terminator.
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            char text[3]{'a', 'b', 'c'};
            StrView const view{text};
            (void)view;
        }));
}

TEST_CASE("a runtime array ending in a terminator does not trap")
{
    CHECK_FALSE(dreadstd_test::dies_by_signal(
        []() -> void
        {
            char text[2]{'a', '\0'};
            StrView const view{text};
            (void)view;
        }));
}
