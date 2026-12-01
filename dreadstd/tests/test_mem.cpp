// Tests for dreadstd::mm::copy, fill, compare and zero -- the byte operations
// over Span.
//
// The constant-evaluated half pins the small cases; the runtime half walks
// every `u8` value for fill and zero and every ordered pair for compare,
// because a byte operation that is wrong at one value is wrong at the boundary
// a buffer eventually hits. `copy`'s overlap precondition is documented, not
// tested: the source and destination aliasing is what the header says is
// undefined, and a test can only observe whatever the platform's memcpy happens
// to do.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/mm/mem.hpp>

#include <doctest/doctest.h>

using dreadstd::core::Array;
using dreadstd::mm::compare;
using dreadstd::mm::copy;
using dreadstd::mm::fill;
using dreadstd::core::Span;
using dreadstd::core::u32;
using dreadstd::core::u8;
using dreadstd::core::usize;
using dreadstd::mm::zero;

namespace
{
constexpr Array<u8, 4> k_source{9, 8, 7, 6};

constexpr auto copy_copies_every_byte() -> bool
{
    Array<u8, 4> destination{};
    usize const copied{copy(Span<u8>{destination.data(), 4},
                            Span<u8 const>{k_source.data(), 4})};
    return copied == 4 &&
           destination[0] == 9 &&
           destination[1] == 8 &&
           destination[2] == 7 &&
           destination[3] == 6;
}
static_assert(copy_copies_every_byte(),
              "copy moves the whole source when the lengths match");

constexpr auto copy_returns_the_shorter_length() -> bool
{
    Array<u8, 4> destination{0xEE, 0xEE, 0xEE, 0xEE};
    usize const copied{copy(Span<u8>{destination.data(), 2},
                            Span<u8 const>{k_source.data(), 4})};
    return copied == 2 &&
           destination[0] == 9 &&
           destination[1] == 8 &&
           destination[2] == 0xEE &&
           destination[3] == 0xEE;
}
static_assert(copy_returns_the_shorter_length(),
              "a short destination copies a prefix");

constexpr auto copy_short_source_leaves_the_tail() -> bool
{
    Array<u8, 4> destination{0xEE, 0xEE, 0xEE, 0xEE};
    usize const copied{copy(Span<u8>{destination.data(), 4},
                            Span<u8 const>{k_source.data(), 2})};
    return copied == 2 &&
           destination[0] == 9 &&
           destination[1] == 8 &&
           destination[2] == 0xEE &&
           destination[3] == 0xEE;
}
static_assert(copy_short_source_leaves_the_tail(),
              "a short source leaves the tail untouched");

constexpr auto fill_writes_one_value() -> bool
{
    Array<u8, 4> buffer{};
    fill(Span<u8>{buffer.data(), 4}, 0xA5);
    return buffer[0] == 0xA5 &&
           buffer[1] == 0xA5 &&
           buffer[2] == 0xA5 &&
           buffer[3] == 0xA5;
}
static_assert(fill_writes_one_value(), "fill writes the value into every byte");

constexpr auto zero_erases() -> bool
{
    Array<u8, 4> buffer{1, 2, 3, 4};
    zero(Span<u8>{buffer.data(), 4});
    return buffer[0] == 0 && buffer[1] == 0 && buffer[2] == 0 && buffer[3] == 0;
}
static_assert(zero_erases(), "zero writes zero into every byte");

constexpr Array<u8, 3> k_first{1, 2, 3};
constexpr Array<u8, 3> k_second{1, 2, 4};
static_assert(compare(Span<u8 const>{k_first.data(), 3},
                      Span<u8 const>{k_first.data(), 3}) == 0,
              "equal views compare equal");
static_assert(compare(Span<u8 const>{k_first.data(), 3},
                      Span<u8 const>{k_second.data(), 3}) < 0,
              "the first differing byte orders the views");
static_assert(compare(Span<u8 const>{k_second.data(), 3},
                      Span<u8 const>{k_first.data(), 3}) > 0,
              "and the order reverses with the arguments");
static_assert(compare(Span<u8 const>{k_first.data(), 2},
                      Span<u8 const>{k_first.data(), 3}) < 0,
              "a prefix sorts before the longer view");
static_assert(compare(Span<u8 const>{k_first.data(), 3},
                      Span<u8 const>{k_first.data(), 2}) > 0,
              "and sorts after it in the other direction");
static_assert(compare(Span<u8 const>{}, Span<u8 const>{}) == 0,
              "two empty views are equal");
}  // namespace

TEST_CASE("fill writes every byte value, exhaustively")
{
    for (u32 value{0}; value < 256; ++value)
    {
        u8 const byte{static_cast<u8>(value)};
        Array<u8, 16> buffer{};
        fill(Span<u8>{buffer.data(), 16}, byte);
        bool matches{true};
        for (u8 const held : buffer)
        {
            matches = matches && held == byte;
        }
        CHECK(matches);
    }
}

TEST_CASE("zero writes zero over a buffer holding every byte value")
{
    Array<u8, 256> buffer{};
    for (u32 index{0}; index < 256; ++index)
    {
        buffer[index] = static_cast<u8>(index);
    }

    zero(Span<u8>{buffer.data(), 256});

    bool all_zero{true};
    for (u8 const held : buffer)
    {
        all_zero = all_zero && held == 0;
    }
    CHECK(all_zero);
}

TEST_CASE("copy moves a buffer holding every byte value")
{
    Array<u8, 256> source{};
    for (u32 index{0}; index < 256; ++index)
    {
        source[index] = static_cast<u8>(index);
    }
    Array<u8, 256> destination{};

    usize const copied{copy(Span<u8>{destination.data(), 256},
                            Span<u8 const>{source.data(), 256})};

    CHECK(copied == 256);
    bool matches{true};
    for (u32 index{0}; index < 256; ++index)
    {
        matches = matches && destination[index] == source[index];
    }
    CHECK(matches);
}

TEST_CASE("copy moves the shorter length and leaves the rest alone")
{
    Array<u8, 2> const source{0x11, 0x22};
    Array<u8, 4> destination{0xEE, 0xEE, 0xEE, 0xEE};

    CHECK(copy(Span<u8>{destination.data(), 4},
               Span<u8 const>{source.data(), 2}) == 2);
    CHECK(destination[0] == 0x11);
    CHECK(destination[1] == 0x22);
    CHECK(destination[2] == 0xEE);
    CHECK(destination[3] == 0xEE);

    Array<u8, 1> short_destination{0xEE};
    CHECK(copy(Span<u8>{short_destination.data(), 1},
               Span<u8 const>{source.data(), 2}) == 1);
    CHECK(short_destination[0] == 0x11);
}

TEST_CASE("copy and fill of an empty view move nothing")
{
    Array<u8, 1> buffer{0x5A};
    CHECK(copy(Span<u8>{}, Span<u8 const>{buffer.data(), 1}) == 0);
    CHECK(copy(Span<u8>{buffer.data(), 1}, Span<u8 const>{}) == 0);
    fill(Span<u8>{}, 0xFF);
    zero(Span<u8>{});
    CHECK(buffer[0] == 0x5A);
}

TEST_CASE("compare orders every ordered pair of byte values, both directions")
{
    using dreadstd::core::isize;
    bool orders{true};
    for (u32 left{0}; left < 256; ++left)
    {
        for (u32 right{0}; right < 256; ++right)
        {
            u8 const left_byte{static_cast<u8>(left)};
            u8 const right_byte{static_cast<u8>(right)};
            isize const forward{compare(Span<u8 const>{&left_byte, 1},
                                        Span<u8 const>{&right_byte, 1})};
            isize const backward{compare(Span<u8 const>{&right_byte, 1},
                                         Span<u8 const>{&left_byte, 1})};
            // Only the sign is the contract: memcmp may return any value of
            // that sign, not just -1/0/1.
            isize const expected{left < right ? -1 : (left > right ? 1 : 0)};
            orders = orders &&
                     (forward < 0 ? -1 : (forward > 0 ? 1 : 0)) == expected &&
                     (backward < 0 ? -1 : (backward > 0 ? 1 : 0)) == -expected;
        }
    }
    CHECK(orders);
}

TEST_CASE("compare is a lexicographic order, not a length or value sum")
{
    Array<u8, 3> const low_first{0x00, 0xFF, 0xFF};
    Array<u8, 3> const high_first{0x01, 0x00, 0x00};

    CHECK(compare(Span<u8 const>{low_first.data(), 3},
                  Span<u8 const>{high_first.data(), 3}) < 0);
    CHECK(compare(Span<u8 const>{high_first.data(), 3},
                  Span<u8 const>{low_first.data(), 3}) > 0);

    Array<u8, 2> const prefix{0x10, 0x20};
    Array<u8, 3> const longer{0x10, 0x20, 0x00};
    CHECK(compare(Span<u8 const>{prefix.data(), 2},
                  Span<u8 const>{longer.data(), 3}) < 0);
    CHECK(compare(Span<u8 const>{longer.data(), 3},
                  Span<u8 const>{prefix.data(), 2}) > 0);
}
