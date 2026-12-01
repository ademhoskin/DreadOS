// Tests for dreadstd::txt::format_to, dreadstd::txt::printk and the Sink
// concept.
//
// Written from the header's contract, not from its implementation: the accepted
// argument set, every integer width at both boundaries, the exact bytes a sink
// receives, and the trailing newline `printk` adds. `format_to` is `constexpr`,
// so the rendering table is `static_assert`s; the trapping halves of the
// contract -- an unmatched brace, a placeholder with no value, a scratch buffer
// that would truncate
// -- kill the process, so a forked child reports those from outside with the
// shared death helper. A wrong format string is a run-time trap by design: the
// format string is data and nothing here reads it in a constraint.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/byte_cast.hpp>
#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/str_view.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/txt/format.hpp>

#include "death.hpp"
#include <doctest/doctest.h>

using dreadstd::core::Array;
using dreadstd::core::contract_violation;
using dreadstd::txt::format_to;
using dreadstd::txt::Formattable;
using dreadstd::core::i16;
using dreadstd::core::i32;
using dreadstd::core::i64;
using dreadstd::core::i8;
using dreadstd::txt::NullSink;
using dreadstd::txt::printk;
using dreadstd::txt::Sink;
using dreadstd::core::String;
using dreadstd::core::StrView;
using dreadstd::core::u16;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreadstd::core::usize;

namespace
{
using dreadstd::core::Unit;

/// A sink that keeps what it is given, so the tests can compare the exact
/// bytes.
///
/// Fixed storage and a length, like every container in the library: a test sink
/// that allocated would not be testing this library's shape.
struct Recorder
{
    Array<char, 256> bytes{};
    usize length{};
    usize writes{};

    constexpr auto write(StrView text) noexcept -> Unit
    {
        ++writes;
        for (u8 byte : text)
        {
            bytes[length] = static_cast<char>(byte);
            ++length;
        }
        return Unit{};
    }

    [[nodiscard]] constexpr auto text() const noexcept -> StrView
    {
        return StrView{bytes.data(), length};
    }
};

/// Thirty bytes, so a view of it is wider than the 24-byte scratch buffer.
constexpr char LONG_TEXT[]{"012345678901234567890123456789"};

/// Renders one argument through `{}` and compares the bytes with `expected`.
///
/// One instantiation per argument type, which is what makes the width-and-sign
/// table below a table rather than a copy-pasted block per type.
template<typename T>
constexpr auto renders_as(T value, StrView expected) -> bool
{
    Recorder sink{};
    format_to(sink, "{}", value);
    return sink.text() == expected;
}

constexpr auto renders_a_whole_message() -> bool
{
    Recorder sink{};
    format_to(sink, "{} + {} = {}", 1, 2, 3);
    return sink.text() == StrView{"1 + 2 = 3", usize{9}};
}

constexpr auto renders_adjacent_placeholders() -> bool
{
    Recorder sink{};
    format_to(sink, "{}{}", 'a', 'b');
    return sink.text() == StrView{"ab", usize{2}};
}

constexpr auto renders_literal_text_only() -> bool
{
    Recorder sink{};
    format_to(sink, "no placeholders here");
    return sink.text() == StrView{"no placeholders here", usize{20}};
}

constexpr auto renders_an_empty_format() -> bool
{
    Recorder sink{};
    format_to(sink, "");
    return sink.text().empty();
}

constexpr auto printk_ends_the_line() -> bool
{
    Recorder sink{};
    printk(sink, "value {}", 7);
    return sink.text() == StrView{"value 7\n", usize{8}};
}

constexpr auto renders_a_literal_argument() -> bool
{
    Recorder sink{};
    format_to(sink, "[{}]", "literal");
    return sink.text() == StrView{"[literal]", usize{9}};
}

constexpr auto null_sink_accepts_everything() -> bool
{
    NullSink sink{};
    format_to(sink, "{} {} {} {}", u64{1}, true, 'c',
              StrView{"text", usize{4}});
    printk(sink, "");
    return true;
}

static_assert(renders_a_whole_message(),
              "literal runs and substituted values, in order");
static_assert(renders_adjacent_placeholders(),
              "there is no separator between placeholders");
static_assert(renders_literal_text_only(),
              "a format string with no placeholder is its own output");
static_assert(renders_an_empty_format(),
              "an empty format string writes no bytes at all");
static_assert(renders_a_literal_argument(),
              "a literal value is viewed through its array bound, with its "
              "terminator dropped");
static_assert(printk_ends_the_line(),
              "@post of printk: one newline after the formatted line");
static_assert(null_sink_accepts_everything(),
              "NullSink is a Sink, whatever the arguments");
}  // namespace

// ---------------------------------------------------------------------------
// The concepts: what a sink is, and which arguments are formattable
// ---------------------------------------------------------------------------

static_assert(Sink<Recorder>, "a type with write(StrView) is a sink");
static_assert(Sink<NullSink>, "a sink that discards is still a sink");
static_assert(!Sink<int>, "a type with no write is not a sink");

static_assert(Formattable<u8> &&
              Formattable<u16> &&
              Formattable<u32> &&
              Formattable<u64>);
static_assert(Formattable<i8> &&
              Formattable<i16> &&
              Formattable<i32> &&
              Formattable<i64>);
static_assert(Formattable<bool> && Formattable<char> && Formattable<StrView>);
static_assert(Formattable<int*> && Formattable<void const*>,
              "pointers render as hex addresses");

// The refusals are the type's definition as much as the acceptances. A pointer
// converts to `bool` and a `double` converts to both `char` and `bool`, so
// these two lines are the reason `detail::append`'s scalar overloads are
// constrained on the exact type: an unconstrained `bool` parameter would accept
// every pointer and render it `true`.
static_assert(Formattable<char const[5]>,
              "a string literal is measured by its array bound");
static_assert(!Formattable<char const*>,
              "a C string states no length, so it is refused");
static_assert(!Formattable<char*>,
              "and a writable C string is the same refusal");
static_assert(!Formattable<String<8>>,
              "pass string.view(); no hidden conversion");
static_assert(!Formattable<double>,
              "no FPU: -mgeneral-regs-only would reject the code");
static_assert(!Formattable<void>);
static_assert(Formattable<usize*>,
              "a pointer is a pointer, whatever it points at");

// ---------------------------------------------------------------------------
// Every width, both signs, at the boundaries
// ---------------------------------------------------------------------------

static_assert(renders_as(u8{0}, StrView{"0", usize{1}}));
static_assert(renders_as(u8{255}, StrView{"255", usize{3}}));
static_assert(renders_as(u16{0}, StrView{"0", usize{1}}));
static_assert(renders_as(u16{65'535}, StrView{"65535", usize{5}}));
static_assert(renders_as(u32{0}, StrView{"0", usize{1}}));
static_assert(renders_as(u32{4'294'967'295u},
                         StrView{"4294967295", usize{10}}));
static_assert(renders_as(u64{0}, StrView{"0", usize{1}}));
static_assert(renders_as(u64{18'446'744'073'709'551'615ull},
                         StrView{"18446744073709551615", usize{20}}),
              "twenty digits is the widest decimal an integer renders to");

static_assert(renders_as(i8{-128}, StrView{"-128", usize{4}}));
static_assert(renders_as(i8{127}, StrView{"127", usize{3}}));
static_assert(renders_as(i16{-32'768}, StrView{"-32768", usize{6}}));
static_assert(renders_as(i16{32'767}, StrView{"32767", usize{5}}));
static_assert(renders_as(i32{-2'147'483'647 - 1},
                         StrView{"-2147483648", usize{11}}));
static_assert(renders_as(i32{2'147'483'647}, StrView{"2147483647", usize{10}}));
static_assert(renders_as(i64{-9'223'372'036'854'775'807ll - 1},
                         StrView{"-9223372036854775808", usize{20}}),
              "the most negative value, whose negation does not fit in i64");
static_assert(renders_as(i64{9'223'372'036'854'775'807ll},
                         StrView{"9223372036854775807", usize{19}}));

// ---------------------------------------------------------------------------
// The other argument kinds
// ---------------------------------------------------------------------------

static_assert(renders_as(true, StrView{"true", usize{4}}));
static_assert(renders_as(false, StrView{"false", usize{5}}));
static_assert(renders_as('a', StrView{"a", usize{1}}),
              "a char is one byte, not a number");
static_assert(renders_as(static_cast<char>('\0'), StrView{"\0", usize{1}}),
              "including a NUL, written as one byte");

static_assert(renders_as(StrView{"as is", usize{5}},
                         StrView{"as is", usize{5}}));
static_assert(renders_as(StrView{}, StrView{}),
              "an empty argument writes nothing");
static_assert(renders_as(StrView{"\0", usize{1}}, StrView{"\0", usize{1}}),
              "the bytes of an argument are not reinterpreted as text");

// ---------------------------------------------------------------------------
// The runtime half: the sink interface, pointers, and a format built at run
// time
// ---------------------------------------------------------------------------

TEST_CASE("a pointer renders as lowercase hex behind 0x")
{
    int value{0};
    int* pointer{&value};
    Recorder sink{};

    format_to(sink, "{}", pointer);

    CHECK(sink.text().starts_with(StrView{"0x", usize{2}}));
    CHECK(sink.text().size() > usize{2});
    CHECK(sink.text().find('x').value() == usize{1});
}

TEST_CASE("a null pointer renders as 0x0")
{
    Recorder sink{};

    format_to(sink, "{}", static_cast<void*>(nullptr));

    CHECK(sink.text() == StrView{"0x0", usize{3}});
}

TEST_CASE("a format string built at run time takes the run-time check")
{
    StrView const format{"{} and {}", usize{9}};
    Recorder sink{};

    format_to(sink, format, 1, 2);

    CHECK(sink.text() == StrView{"1 and 2", usize{7}});
}

TEST_CASE("NullSink is usable at run time and discards")
{
    NullSink sink{};

    format_to(sink, "{}", 42);
    printk(sink, "{}", u64{18'446'744'073'709'551'615ull});
}

// ---------------------------------------------------------------------------
// The trapping preconditions
// ---------------------------------------------------------------------------

TEST_CASE("an unmatched open brace traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            NullSink sink{};
            format_to(sink, "{} {", 1, 2);
        }));
}

TEST_CASE("an unmatched close brace traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            NullSink sink{};
            format_to(sink, "a}b");
        }));
}

TEST_CASE("more placeholders than values traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            NullSink sink{};
            format_to(sink, "{} {}", 1);
        }));
}

TEST_CASE("more values than placeholders traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            NullSink sink{};
            format_to(sink, "{}", 1, 2);
        }));
}

TEST_CASE("a format string built at run time takes the same trap")
{
    // The braces above are reached through one scan of the bytes; this case
    // says the scan is not special-cased for a string the compiler can see.
    StrView const format{"{} {", usize{4}};

    CHECK(dreadstd_test::dies_by_signal(
        [&format]() -> void
        {
            NullSink sink{};
            format_to(sink, format, 1, 2);
        }));
}

TEST_CASE("a view longer than the scratch buffer traps in append")
{
    using dreadstd::txt::detail::append;
    using dreadstd::txt::detail::ARGUMENT_BUFFER_SIZE;
    // `format_to` writes a view straight to the sink and so never reaches this
    // precondition; it is tested because a scratch buffer that truncated
    // silently is exactly what the precondition exists to refuse.
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<char, ARGUMENT_BUFFER_SIZE> buffer{};
            char length{0};
            append(buffer, length, StrView{LONG_TEXT});
        }));
}

TEST_CASE("a placeholder at the very end of the format string is well formed")
{
    CHECK_FALSE(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Recorder sink{};
            format_to(sink, StrView{"{}", usize{2}}, 9);
            if (sink.text() != StrView{"9", usize{1}})
            {
                contract_violation();
            }
        }));
}

TEST_CASE("braces written back to back are two placeholders, not one")
{
    CHECK_FALSE(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Recorder sink{};
            format_to(sink, StrView{"{}{}", usize{4}}, 1, 2);
            if (sink.text() != StrView{"12", usize{2}})
            {
                contract_violation();
            }
        }));
}

// ---------------------------------------------------------------------------
// The arithmetic boundaries: zero and the most negative integer, a view that
// exactly fills the scratch buffer, a copy at a non-zero offset, a pointer
// whose low nibble is ten, and a format string whose last byte is a brace.
// ---------------------------------------------------------------------------

namespace
{
namespace fmt_detail = dreadstd::txt::detail;

static_assert(renders_as(i32{0}, StrView{"0", usize{1}}),
              "zero is not negative and renders without a sign");
static_assert(renders_as(i32{-1}, StrView{"-1", usize{2}}),
              "a negative magnitude is the two's complement negation plus one");

constexpr auto append_accepts_an_exact_fit() -> bool
{
    Array<char, fmt_detail::ARGUMENT_BUFFER_SIZE> buffer{};
    Array<char, fmt_detail::ARGUMENT_BUFFER_SIZE> source{};
    for (char& byte : source)
    {
        byte = 'x';
    }
    char length{0};
    fmt_detail::append(
        buffer, length,
        StrView{source.data(), static_cast<usize>(sizeof(source))});
    return static_cast<usize>(length) == sizeof(source) &&
           buffer[0] == 'x' &&
           buffer[fmt_detail::ARGUMENT_BUFFER_SIZE - 1] == 'x';
}
static_assert(
    append_accepts_an_exact_fit(),
    "a view that exactly fills the remaining space is not a violation");

constexpr auto append_copies_exactly_the_view() -> bool
{
    Array<char, fmt_detail::ARGUMENT_BUFFER_SIZE> buffer{};
    for (char& byte : buffer)
    {
        byte = 'x';
    }
    Array<char, 4> const source{'a', 'b', 'c', 'd'};
    char length{0};
    fmt_detail::append(buffer, length, StrView{source.data(), usize{3}});
    return buffer[0] == 'a' &&
           buffer[1] == 'b' &&
           buffer[2] == 'c' &&
           buffer[3] == 'x' &&
           static_cast<usize>(length) == 3;
}
static_assert(
    append_copies_exactly_the_view(),
    "the copy loop stops before the byte at size(), and advances by size()");

constexpr auto append_at_an_offset_keeps_the_prefix() -> bool
{
    Array<char, fmt_detail::ARGUMENT_BUFFER_SIZE> buffer{};
    char length{10};
    fmt_detail::append(buffer, length, StrView{"abc", usize{3}});
    return buffer[9] == '\0' &&
           buffer[10] == 'a' &&
           buffer[11] == 'b' &&
           buffer[12] == 'c' &&
           buffer[13] == '\0' &&
           static_cast<usize>(length) == 13;
}
static_assert(append_at_an_offset_keeps_the_prefix(),
              "an offset copy writes position + i, and the new length is "
              "position + size");

constexpr auto format_scans_only_the_view() -> bool
{
    Array<char, 2> const bytes{'{', '}'};
    Recorder sink{};
    format_to(sink, StrView{bytes.data(), usize{0}});
    return sink.text().empty() && sink.writes == 0;
}
static_assert(
    format_scans_only_the_view(),
    "the scan stops at size(), even when the byte after it is a brace");

constexpr auto format_substitutes_one_placeholder() -> bool
{
    Recorder sink{};
    format_to(sink, "{}", 1);
    return sink.text() == StrView{"1", usize{1}} && sink.writes == 1;
}
static_assert(format_substitutes_one_placeholder(),
              "a placeholder and no literal text is one write, not an empty "
              "one either side");

constexpr auto format_writes_the_exact_trailing_literal() -> bool
{
    Array<char, 8> const bytes{'a', '{', '}', 'b', 'X', 'Y', 'Z', '\0'};
    Recorder sink{};
    format_to(sink, StrView{bytes.data(), usize{4}}, 1);
    return sink.text() == StrView{"a1b", usize{3}};
}
static_assert(format_writes_the_exact_trailing_literal(),
              "the trailing literal is size() - literal_start bytes, not "
              "size() + literal_start");
}  // namespace

TEST_CASE("the format arithmetic boundaries execute at run time too")
{
    // static_asserts are gone before a mutant exists; these calls run the same
    // boundary expressions against the mutated code.
    CHECK(renders_as(i32{0}, StrView{"0", usize{1}}));
    CHECK(renders_as(i32{-1}, StrView{"-1", usize{2}}));
    CHECK(append_accepts_an_exact_fit());
    CHECK(append_copies_exactly_the_view());
    CHECK(append_at_an_offset_keeps_the_prefix());
    CHECK(format_scans_only_the_view());
    CHECK(format_substitutes_one_placeholder());
    CHECK(format_writes_the_exact_trailing_literal());
}

TEST_CASE("a pointer whose low nibble is ten renders the letter a")
{
    using dreadstd::core::bit_cast;

    Recorder ten{};
    int* nibble_ten{bit_cast<int*>(usize{0xA})};
    format_to(ten, "{}", nibble_ten);
    CHECK(ten.text() == StrView{"0xa", usize{3}});

    // A non-zero offset distinguishes `lead + offset` from `lead - offset`.
    Recorder eleven{};
    int* nibble_eleven{bit_cast<int*>(usize{0xB})};
    format_to(eleven, "{}", nibble_eleven);
    CHECK(eleven.text() == StrView{"0xb", usize{3}});
}

TEST_CASE("an open brace at the end of the view traps even when the next byte "
          "is a brace")
{
    Array<char, 2> const bytes{'{', '}'};
    StrView const format{bytes.data(), usize{1}};

    CHECK(dreadstd_test::dies_by_signal(
        [&format]() -> void
        {
            Recorder sink{};
            format_to(sink, format, 7);
        }));
}

TEST_CASE("a view does not fit after a prefix traps in append")
{
    using fmt_detail::append;
    // Padding after the scratch buffer keeps the mutant's one-byte overrun
    // in-bounds, so the case reports "did not trap" instead of dying from the
    // overrun and accidentally looking like the original.
    struct PaddedBuffer
    {
        Array<char, fmt_detail::ARGUMENT_BUFFER_SIZE> buffer{};
        Array<char, fmt_detail::ARGUMENT_BUFFER_SIZE> padding{};
    };
    static_assert(sizeof(PaddedBuffer) == 2 * fmt_detail::ARGUMENT_BUFFER_SIZE);

    auto const count{[](u32 value) -> usize
                     {
                         u32 volatile copy{value};
                         return static_cast<usize>(copy);
                     }};

    CHECK(dreadstd_test::dies_by_signal(
        [count]() -> void
        {
            PaddedBuffer storage{};
            char length{
                static_cast<char>(count(fmt_detail::ARGUMENT_BUFFER_SIZE - 4))};
            append(storage.buffer, length, StrView{"12345", count(5)});
        }));
}
