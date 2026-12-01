// Tests for dreadstd::core::Flags -- a set of enumerators of one enumeration,
// one word.
//
// Written from the header's contract, not from its implementation: every case
// below is a sentence from the @file block or a member's @post, turned into an
// assertion. The compile-time half is the whole positive surface; the negative
// surface (what must NOT compile) lives in
// tests/compile_fail/flags_refusals.cpp, because a passing test can never prove
// that an expression is rejected.
//
// The exceptions to "static_assert only" are the two runtime cases at the end:
// they exist to keep the header usable at run time, not to prove behaviour.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/flags.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/sync/atomic.hpp>

#include <doctest/doctest.h>

using dreadstd::sync::Atomic;
using dreadstd::core::FlagEnum;
using dreadstd::core::Flags;
using dreadstd::core::detail::is_default_constructible_v;
using dreadstd::core::detail::is_trivially_copyable_v;
using dreadstd::core::Result;

namespace
{
/// The flag-enum shape: scoped, unsigned underlying, one bit per enumerator.
enum class Perm : unsigned
{
    read  = 1u << 0u,
    write = 1u << 1u,
    exec  = 1u << 2u,
    rw    = (1u << 0u) |
        (1u << 1u)  ///< a named combination, which `contains` reads all-of
};

/// An enumeration whose underlying type is narrower than `int`, so the storage
/// is one byte and every OR inside the header has to be cast back down.
enum class Reg : unsigned char
{
    enable = 1u,
    irq    = 2u
};

/// A scoped enumeration with a signed underlying type: refused, because a mask
/// that can be negative contradicts what the type is for.
enum class SignedBits : int
{
    bit = 1
};

/// A scoped enumeration with no declared underlying type: `int`, so refused.
enum class ScopedDefault
{
    a = 1
};

/// An unscoped enumeration with no declared type. The compiler picks, and on
/// this target it picks `unsigned` for a non-negative range -- which is exactly
/// why the header tells the author to declare the type instead of relying on
/// it.
enum Plain
{
    plain_a
};

/// A type that is not an enumeration at all.
struct NotAnEnum
{
    int payload;
};

enum class Err : unsigned char
{
    full
};

/// Detects whether `Flags<E>` is instantiable at all, which is how the
/// concept's refusal is tested without the compile-fail harness.
template<typename E>
concept IsFlags = requires { typename Flags<E>; };
}  // namespace

// ---------------------------------------------------------------------------
// FlagEnum: which enumerations the type accepts
// ---------------------------------------------------------------------------

static_assert(FlagEnum<Perm>,
              "a scoped enumerator with an unsigned underlying type");
static_assert(FlagEnum<Reg>, "unsigned char is unsigned too");
static_assert(!FlagEnum<SignedBits>, "a signed underlying type is refused");
static_assert(!FlagEnum<ScopedDefault>,
              "a scoped enum with no declared type is int, which is signed");
static_assert(FlagEnum<Plain>,
              "an unscoped one takes the compiler's pick, unsigned here");
static_assert(!FlagEnum<int>, "an integer is not an enumeration");
static_assert(!FlagEnum<NotAnEnum>, "a class type is not an enumeration");
static_assert(!FlagEnum<Perm*>, "a pointer to an enumeration is not one");

static_assert(IsFlags<Perm>);
static_assert(!IsFlags<SignedBits>);
static_assert(!IsFlags<int>);

// ---------------------------------------------------------------------------
// Construction: the empty set, one enumerator, several
// ---------------------------------------------------------------------------

static_assert(Flags<Perm>{}.none(), "default construction is the empty set");
static_assert(!Flags<Perm>{}.any());
static_assert(Flags<Perm>{}.underlying() == 0u,
              "the empty set is the zero word");

static_assert(Flags<Perm>{Perm::read}.contains(Perm::read),
              "@post of Flags(E)");
static_assert(!Flags<Perm>{Perm::read}.contains(Perm::write));
static_assert(Flags<Perm>{Perm::read}.underlying() == 1u);

static_assert(Flags{Perm::read, Perm::write}.underlying() == 3u,
              "the pack constructor ORs");
static_assert(Flags{Perm::read, Perm::write}.contains(Perm::read));
static_assert(Flags{Perm::read, Perm::write}.contains(Perm::write));
static_assert(Flags<Perm>{Perm::read, Perm::write, Perm::exec}.underlying() ==
              7u);

// Deduction from the arguments is the reason the guide exists.
static_assert(Flags{Perm::read, Perm::exec}.underlying() == 5u);
static_assert(Flags{Reg::enable, Reg::irq}.underlying() == 3u);

// ---------------------------------------------------------------------------
// from_bits / underlying: the two named doors to the word
// ---------------------------------------------------------------------------

static_assert(Flags<Perm>::from_bits(0u).none(),
              "the zero word is the empty set");
static_assert(Flags<Perm>::from_bits(3u).contains(Perm::rw),
              "a word that names a set");
static_assert(Flags<Perm>::from_bits(3u).underlying() == 3u, "round trip");

// A device register reads whatever it reads: bits that name no enumerator are
// kept, not masked away. 0x80 is above every enumerator of Perm.
static_assert(Flags<Perm>::from_bits(0x80u).any(),
              "unknown bits are still bits");
static_assert(Flags<Perm>::from_bits(0x80u).underlying() == 0x80u,
              "and they survive the round trip");
static_assert(!Flags<Perm>::from_bits(0x80u).contains(Perm::read),
              "but they name no enumerator");

// ---------------------------------------------------------------------------
// contains: all-of, not any-of
// ---------------------------------------------------------------------------

static_assert(Flags<Perm>{Perm::rw}.contains(Perm::read),
              "a combination contains its parts");
static_assert(Flags<Perm>{Perm::rw}.contains(Perm::rw));

// The half that makes all-of the right definition: one bit of a combination is
// not the combination.
static_assert(!Flags<Perm>{Perm::read}.contains(Perm::rw),
              "one bit is not the pair");
static_assert(!Flags<Perm>{Perm::exec}.contains(Perm::rw));

// ---------------------------------------------------------------------------
// with / without: the non-mutating edits
// ---------------------------------------------------------------------------

constexpr Flags<Perm> k_read{Perm::read};

static_assert(k_read.with(Perm::write).contains(Perm::rw), "with adds");
static_assert(!k_read.contains(Perm::write), "and leaves the original alone");
static_assert(k_read.with(Perm::read) == k_read,
              "adding a present flag is a no-op");

static_assert(k_read.without(Perm::read).none(), "without clears");
static_assert(k_read.without(Perm::write) == k_read,
              "clearing an absent flag is a no-op");
static_assert(!k_read.without(Perm::read).contains(Perm::read),
              "and the original is unchanged");

static_assert(Flags{Perm::read, Perm::write}.without(Perm::rw).none(),
              "clearing a combination clears both halves");

// ---------------------------------------------------------------------------
// Operators: the same questions, spelled as expressions
// ---------------------------------------------------------------------------

static_assert((Flags{Perm::read} | Perm::write).underlying() == 3u,
              "Flags | E converts the right side");
static_assert((Perm::read | Flags{Perm::write}).underlying() == 3u,
              "and the left");
static_assert(
    (Flags<Perm>{Perm::read} | Flags<Perm>{Perm::write}).underlying() == 3u);
static_assert((Flags{Perm::read} & Flags{Perm::rw}).underlying() == 1u,
              "intersection");
static_assert((Flags{Perm::read} & Flags{Perm::write}).none());
static_assert(Flags{Perm::read} == Flags<Perm>::from_bits(1u),
              "== compares words");
static_assert(Flags{Perm::read} != Flags{Perm::write});

constexpr auto in_place() -> Flags<Perm>
{
    Flags<Perm> set{};
    set |= Perm::read;
    set |= Perm::write;
    set &= Perm::rw;
    return set;
}
static_assert(in_place().underlying() == 3u,
              "in-place operators mutate the receiver");

// ---------------------------------------------------------------------------
// What is not there: each of these must stay unrepresentable
// ---------------------------------------------------------------------------

// Each absent expression is asked through a concept, because the question has
// to be dependent on the enumeration: a non-dependent ill-formed expression
// inside a requires-expression is a hard error, not a `false`. This is the same
// reason `tests/test_traits.cpp` asks `has_underlying_v<T>` rather than naming
// the type.
template<typename E>
concept ConvertsToWord = requires(Flags<E> set) { static_cast<unsigned>(set); };

template<typename E>
concept ConvertsFromWord = requires { static_cast<Flags<E>>(1u); };

template<typename E>
concept Shifts = requires(Flags<E> set) { set << 2u; };

template<typename E>
concept Adds = requires(Flags<E> set) { set + set; };

template<typename E>
concept Complements = requires(Flags<E> set) { ~set; };

template<typename E>
concept Truthy = requires(Flags<E> set) { set ? 1 : 2; };

template<typename E>
concept ComparesWithWord = requires(Flags<E> set) { set == 3u; };

template<typename A, typename B>
concept MixesEnums = requires(Flags<A> a, Flags<B> b) { a | b; };

// No conversion to the word, in either direction.
static_assert(!ConvertsToWord<Perm>);
static_assert(!ConvertsFromWord<Perm>);

// No word arithmetic, no complement, no truthiness, no comparison with a
// number.
static_assert(!Shifts<Perm>);
static_assert(!Adds<Perm>);
static_assert(!Complements<Perm>);
static_assert(!Truthy<Perm>);
static_assert(!ComparesWithWord<Perm>);

template<typename E>
concept OrsWithWord = requires(Flags<E> set) { set | 3u; };

template<typename E>
concept WordOrsWith = requires(Flags<E> set) { 3u | set; };

// No mixing of two enumerations, and no integer on either side of an operator:
// the mixed overloads take an `E`, not the underlying word.
static_assert(!MixesEnums<Perm, Reg>);
static_assert(!OrsWithWord<Perm>);
static_assert(!WordOrsWith<Perm>);

// ---------------------------------------------------------------------------
// Layout and composition with the rest of the library
// ---------------------------------------------------------------------------

static_assert(sizeof(Flags<Perm>) == sizeof(unsigned),
              "one word, whatever the enumerators");
static_assert(alignof(Flags<Perm>) == alignof(unsigned));
static_assert(sizeof(Flags<Reg>) == sizeof(unsigned char),
              "an 8-bit enum gives an 8-bit set");
static_assert(alignof(Flags<Reg>) == alignof(unsigned char));

static_assert(is_trivially_copyable_v<Flags<Perm>>, "a set is copied as bytes");
static_assert(is_trivially_copyable_v<Flags<Reg>>);
static_assert(is_default_constructible_v<Flags<Perm>>,
              "which is what a Result payload needs");

// The two containers that reject a type without those properties must accept
// it.
static_assert(
    requires { typename Result<Flags<Perm>, Err>; },
    "usable as a Result payload");
static_assert(
    requires { typename Atomic<Flags<Perm>>; }, "usable inside an Atomic");
static_assert(
    requires { typename Atomic<Flags<Reg>>; },
    "a 1-byte set is still lock-free");

// ---------------------------------------------------------------------------
// The runtime half: two cases, because "works in a constant expression" is not
// the same claim as "works on a value that arrived at run time".
// ---------------------------------------------------------------------------

TEST_CASE("a set built from a run-time word behaves like a constant one")
{
    unsigned const from_device{0x0Bu};  // read, write, and a reserved bit

    Flags<Perm> const set{Flags<Perm>::from_bits(from_device)};

    CHECK(set.contains(Perm::read));
    CHECK(set.contains(Perm::rw));
    CHECK_FALSE(set.contains(Perm::exec));
    CHECK(set.underlying() == from_device);
    CHECK(set.without(Perm::read).underlying() == 0x0Au);
}

TEST_CASE("in-place operators accumulate")
{
    Flags<Perm> set{};

    CHECK(set.none());

    set |= Perm::read;
    set |= Perm::write;
    CHECK(set.underlying() == 0x03u);

    set &= Perm::rw;
    CHECK(set.underlying() == 0x03u);

    set &= Perm::read;
    CHECK(set.underlying() == 0x01u);
    CHECK(set == Flags<Perm>{Perm::read});
}
