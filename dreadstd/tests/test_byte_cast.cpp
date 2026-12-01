// Tests for dreadstd::core::byte_cast -- an object as its bytes, and a value's
// bits as another type.
//
// Written from the header's contract, not from its implementation: each case is
// a sentence from the @file block or a member's @note turned into an assertion.
// The compile-time half asks what the overload set accepts; the runtime half
// exists because `as_byte_span` cannot be constant-evaluated at all -- a
// `reinterpret_cast` is not permitted in a constant expression -- so the
// aliasing claim has no compile-time form.
//
// The refusals are asked through concepts: a concept proves the overload set
// does not accept an expression, which is the strongest statement a passing
// test can make about code that must not compile.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/byte_cast.hpp>
#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

#include <utility>

#include <doctest/doctest.h>

using dreadstd::core::Array;
using dreadstd::core::as_byte_span;
using dreadstd::core::as_const_byte_span;
using dreadstd::core::bit_cast;
using dreadstd::core::ByteViewable;
using dreadstd::core::i32;
using dreadstd::core::i8;
using dreadstd::core::detail::is_same_v;
using dreadstd::core::Span;
using dreadstd::core::u16;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;

namespace
{
using std::declval;

/// A trivially copyable aggregate: its bytes are its value.
struct Word
{
    u32 value;
};

/// A byte array of the same size as `Word`, so the two sides of a `bit_cast`
/// match.
struct Quad
{
    Array<u8, 4> bytes{};
};

/// A user-provided copy constructor is what stops a type being trivially
/// copyable -- a default constructor or a member initializer does not -- and a
/// type whose copy is not trivial is exactly what the view must refuse.
struct WithCopy
{
    WithCopy(WithCopy const&) noexcept
    {
    }
    u32 value;
};

/// So is a user-provided destructor. The body writes a member on purpose: an
/// empty one would be `= default`, which is trivial again and would be
/// trivially copyable, making the case below vacuous.
struct WithDtor
{
    ~WithDtor()
    {
        value = 0;
    }
    u32 value;
};

/// Whether the writable view accepts `T`.
template<typename T>
concept WritableView = requires(T& value) { as_byte_span(value); };

/// Whether the read-only view accepts `T`.
template<typename T>
concept ReadableView = requires(T const& value) { as_const_byte_span(value); };

/// Whether `bit_cast<To>` accepts a `From`.
template<typename To, typename From>
concept BitCasts = requires(From const& source) { bit_cast<To>(source); };
}  // namespace

// ---------------------------------------------------------------------------
// ByteViewable: what the views accept
// ---------------------------------------------------------------------------

static_assert(ByteViewable<u8>);
static_assert(ByteViewable<u32>);
static_assert(ByteViewable<u64>);
static_assert(ByteViewable<Word>,
              "an aggregate of plain members is trivially copyable");
static_assert(ByteViewable<Quad>);
static_assert(ByteViewable<u32*>, "a pointer is trivially copyable too");
static_assert(ByteViewable<u8[4]>,
              "so is an array of a trivially copyable type");

// cv-qualified types are refused by the constraint, not by an error at the
// cast.
static_assert(!ByteViewable<u32 const>,
              "a const object cannot be viewed as writable");
static_assert(!ByteViewable<u32 volatile>,
              "and volatile cannot survive the cast to u8");
static_assert(!ByteViewable<u32 const volatile>);

// Types whose object representation is not just their value.
static_assert(!ByteViewable<WithCopy>,
              "a copy that is not trivial is work a byte view would skip");
static_assert(!ByteViewable<WithDtor>,
              "a destructor is work a byte view would skip");
static_assert(!ByteViewable<Word&>, "a reference has no object representation");
static_assert(!ByteViewable<void>);

// ---------------------------------------------------------------------------
// The views: which argument each one takes, and what it returns
// ---------------------------------------------------------------------------

// The return type is the whole contract of a view: `Span<u8>` writes, `Span<u8
// const>` cannot. `std::declval` is the standard spelling for "an lvalue of
// this type, never built": the operands are unevaluated, so no object is needed
// and none is created.
static_assert(is_same_v<decltype(as_byte_span(declval<Word&>())), Span<u8>>,
              "the writable view is Span<u8>");
static_assert(
    is_same_v<decltype(as_const_byte_span(declval<Word&>())), Span<u8 const>>,
    "the read-only view is Span<u8 const>, even from a mutable object");
static_assert(is_same_v<decltype(as_const_byte_span(declval<Word const&>())),
                        Span<u8 const>>,
              "and from a const object");
static_assert(is_same_v<decltype(as_byte_span(declval<Word&>()).data()), u8*>);
static_assert(is_same_v<decltype(as_const_byte_span(declval<Word&>()).data()),
                        u8 const*>);

static_assert(WritableView<u32>);
static_assert(WritableView<Word>);
static_assert(WritableView<u8[4]>, "a raw buffer is the common case");
static_assert(!WritableView<u32 const>,
              "the writable view refuses a const object");
static_assert(!WritableView<Word const>);
static_assert(!WritableView<WithDtor>);

static_assert(ReadableView<u32>);
static_assert(ReadableView<u32 const>,
              "the read-only view accepts a const object");
static_assert(ReadableView<Word>);
static_assert(ReadableView<Word const>);
static_assert(!ReadableView<WithDtor>);

// ---------------------------------------------------------------------------
// bit_cast: the constraint
// ---------------------------------------------------------------------------

static_assert(BitCasts<u32, u32>, "the identity is allowed");
static_assert(BitCasts<i32, u32>,
              "signedness is a reading of the bits, not a restriction");
static_assert(BitCasts<Quad, u32>, "a struct of the same size is allowed");
static_assert(BitCasts<u32, Quad>);
static_assert(BitCasts<u64, u64>);
static_assert(BitCasts<u32*, u32*>);
static_assert(BitCasts<u64, u32*>, "a pointer is one word on this target");

static_assert(!BitCasts<u64, u32>,
              "a size mismatch is refused by the constraint");
static_assert(!BitCasts<u32, u8>);
static_assert(!BitCasts<u16, Quad>);
static_assert(!BitCasts<u32, WithCopy>,
              "a non-trivially-copyable source is refused");
static_assert(!BitCasts<WithDtor, u32>,
              "and a non-trivially-copyable destination");
static_assert(!BitCasts<u32 const, u32>,
              "a cv-qualified destination is refused");

// ---------------------------------------------------------------------------
// bit_cast: value cases, all in constant expressions
// ---------------------------------------------------------------------------

// The identity: copying a value's bits into the same type returns the value.
static_assert(bit_cast<u32>(u32{0xDEADBEEF}) == u32{0xDEADBEEF});
static_assert(bit_cast<u64>(u64{0}) == u64{0});

// Signedness is only a reading of the same bits, which is the whole point.
static_assert(bit_cast<i32>(u32{0xFFFFFFFF}) == -1);
static_assert(bit_cast<u8>(i8{-1}) == u8{0xFF});

// IEEE-754 single precision: 1.0f and -2.0f, from the compiler's own
// representation.
static_assert(bit_cast<u32>(1.0f) == u32{0x3F800000});
static_assert(bit_cast<u32>(-2.0f) == u32{0xC0000000});

// A struct and a word of the same size, in both directions.
static_assert(bit_cast<u32>(bit_cast<Quad>(u32{0x01020304})) == u32{0x01020304},
              "a round trip through a byte array returns the bits unchanged");
static_assert(bit_cast<Quad>(u32{0}).bytes[0] == u8{0},
              "and a zero word is zero bytes");
// A named constant so the case below reads without a brace nest.
constexpr Quad k_nonzero_bytes{
    {1, 2, 3, 4}
};
static_assert(bit_cast<u32>(k_nonzero_bytes) != u32{0},
              "four nonzero bytes are a nonzero word");

// bit_cast is a value copy, so the source is untouched and may be a temporary.
constexpr u32 k_pattern{0xA5A5A5A5};
static_assert(bit_cast<u32>(k_pattern) == k_pattern);
static_assert(k_pattern == 0xA5A5A5A5,
              "the source of a bit_cast is not modified");

// ---------------------------------------------------------------------------
// The runtime half
// ---------------------------------------------------------------------------

TEST_CASE("a writable view aliases the object it was built from")
{
    Array<u8, 4> raw{1, 2, 3, 4};
    Span<u8> view{as_byte_span(raw)};

    CHECK(view.size() == sizeof(raw));
    CHECK(view.size_bytes() == sizeof(raw));
    CHECK(static_cast<void*>(view.data()) == static_cast<void*>(raw.data()));

    view[1] = 9;
    CHECK(raw[1] == 9);
    CHECK(raw[0] == 1);
    CHECK(raw[2] == 3);
}

TEST_CASE("a read-only view reads the same bytes and cannot write them")
{
    Array<u8, 3> const bytes{7, 8, 9};
    Span<u8 const> view{as_const_byte_span(bytes)};

    CHECK(view.size() == sizeof(bytes));
    CHECK(view[0] == 7);
    CHECK(view[1] == 8);
    CHECK(view[2] == 9);
    CHECK(static_cast<void const*>(view.data()) ==
          static_cast<void const*>(bytes.data()));

    // The element type is const-qualified: this would not compile.
    static_assert(is_same_v<decltype(view[0]), u8 const&>);
}

TEST_CASE("the two views describe one object's bytes")
{
    using dreadstd::core::usize;
    Word word{0x11223344u};
    Span<u8> writable{as_byte_span(word)};
    Span<u8 const> readable{as_const_byte_span(word)};

    REQUIRE(writable.size() == sizeof(Word));
    REQUIRE(writable.size() == readable.size());
    for (usize index{0}; index < writable.size(); ++index)
    {
        CHECK(writable[index] == readable[index]);
    }

    writable[0] = 0xAB;
    CHECK(readable[0] == 0xAB);
    CHECK(as_const_byte_span(word)[0] == 0xAB);
    CHECK(word.value != 0x11223344u);
}

TEST_CASE("the view covers a whole object, not a member of it")
{
    Array<Word, 2> words{
        .values = {{.value = 1}, {.value = 2}}
    };

    CHECK(as_byte_span(words[0]).size() == sizeof(Word));
    CHECK(as_byte_span(words).size() == sizeof(words));
    CHECK(as_const_byte_span(words[1]).size() == sizeof(Word));
}

TEST_CASE("bit_cast round-trips a pointer at run time")
{
    u32 value{0x01020304u};
    u32* const address{&value};

    CHECK(bit_cast<u32*>(address) == address);
    CHECK(*bit_cast<u32*>(address) == value);
    CHECK(bit_cast<u32>(bit_cast<Quad>(u32{0x01020304u})) == u32{0x01020304u});
}
