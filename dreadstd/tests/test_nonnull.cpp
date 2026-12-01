// Tests for dreadstd::core::NonNull -- a pointer whose value is never null.
//
// Written from the header's contract: every case is a sentence from the @file
// block or a member's @pre/@return, turned into an assertion. The compile-time
// half covers the layout, triviality and the refusals (no default construction,
// no null comparison, no conversion, no arithmetic); the runtime half covers
// the trapping constructor, which a passing test cannot observe in-process.

#include <dreadstd/core/nonnull.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/widths.hpp>

#include <type_traits>

#include "death.hpp"
#include <doctest/doctest.h>

using dreadstd::core::NonNull;
using dreadstd::core::NullError;
using dreadstd::core::Result;
using dreadstd::core::u32;

namespace
{
/// A pointee with a member, so `operator->` has something to reach.
struct Sample
{
    u32 value;
};

constexpr Sample k_sample{.value = 7};
constexpr Sample k_other{.value = 9};

/// The refusals are asked through concepts, because a non-dependent ill-formed
/// expression is a hard error rather than `false`.
template<typename N>
concept HasDefaultConstruction = requires { N{}; };

template<typename N>
concept ComparesWithNull = requires(N nonnull) { nonnull == nullptr; };

template<typename N>
concept ConvertsToBool = requires(N nonnull) { static_cast<bool>(nonnull); };

template<typename N>
concept HasArithmetic = requires(N nonnull) { nonnull + 1; };
}  // namespace

// ---------------------------------------------------------------------------
// Layout and storage properties
// ---------------------------------------------------------------------------

static_assert(sizeof(NonNull<u32>) == sizeof(u32*),
              "the invariant costs no bytes");
static_assert(sizeof(NonNull<Sample>) == sizeof(Sample*),
              "the pointee's size is irrelevant");
static_assert(alignof(NonNull<u32>) == alignof(u32*),
              "and it brings only the pointer's alignment");
static_assert(std::is_trivially_copyable_v<NonNull<u32>>,
              "memcpy-able, like the pointer it wraps");
static_assert(std::is_trivially_destructible_v<NonNull<u32>>,
              "no destructor work");

// No default constructor: there is no non-null value to default to, which is
// also why NonNull cannot be a Result payload.
static_assert(!HasDefaultConstruction<NonNull<u32>>,
              "a NonNull cannot be default constructed");

// The constructor is explicit and the type refuses the surrounding pointer
// vocabulary: no implicit conversion in, no comparison with null, no bool
// conversion, no arithmetic.
static_assert(std::is_constructible_v<NonNull<u32>, u32*>,
              "explicit construction is allowed");
static_assert(!std::is_convertible_v<u32*, NonNull<u32>>, "but not implicitly");
static_assert(!ComparesWithNull<NonNull<u32>>,
              "nullptr is not a value a NonNull can be compared to");
static_assert(!ConvertsToBool<NonNull<u32>>,
              "no operator bool: the type is not a predicate");
static_assert(!HasArithmetic<NonNull<u32>>, "no pointer arithmetic");

// `from` takes and returns a pointer: Result requires a default-constructible
// payload, and NonNull deliberately has none.
static_assert(std::is_same_v<decltype(NonNull<u32>::from(nullptr)),
                             Result<u32*, NullError>>,
              "from returns the pointer behind the check");

// ---------------------------------------------------------------------------
// The invariant and the accessors
// ---------------------------------------------------------------------------

static_assert(NonNull<Sample const>{&k_sample}.get() == &k_sample,
              "get returns the stored pointer");

constexpr auto dereferenced() -> u32
{
    NonNull<Sample const> const pointer{&k_sample};
    return (*pointer).value;
}
static_assert(dereferenced() == 7, "operator* reaches the pointee");

constexpr auto member_through_arrow() -> u32
{
    NonNull<Sample const> const pointer{&k_sample};
    return pointer->value;
}
static_assert(member_through_arrow() == 7, "operator-> reaches the member");

static_assert(NonNull<Sample const>{&k_sample} ==
                  NonNull<Sample const>{&k_sample},
              "the same pointer compares equal");
static_assert(!(NonNull<Sample const>{&k_sample} ==
                NonNull<Sample const>{&k_other}),
              "different pointers compare unequal");

// A const pointee is a distinct instantiation and works the same way.
constexpr u32 k_constant{11};
static_assert(*NonNull<u32 const>{&k_constant} == 11, "const pointees work");

// ---------------------------------------------------------------------------
// from: the checked path
// ---------------------------------------------------------------------------

static_assert(NonNull<Sample const>::from(&k_sample).has_value(),
              "from accepts a non-null pointer");
static_assert(NonNull<Sample const>::from(&k_sample).value() == &k_sample,
              "and hands the same pointer back");

static_assert(!NonNull<Sample>::from(nullptr).has_value(), "from refuses null");
static_assert(NonNull<Sample>::from(nullptr).error() == NullError::Null,
              "and says why");

// ---------------------------------------------------------------------------
// Runtime: construction from a non-null pointer and from null
// ---------------------------------------------------------------------------

TEST_CASE("a NonNull built from a non-null pointer dereferences")
{
    Sample sample{42};
    NonNull<Sample> const pointer{&sample};
    CHECK(pointer.get() == &sample);
    CHECK(pointer->value == 42);
    CHECK((*pointer).value == 42);
}

TEST_CASE("from returns the pointer on success and the error on null")
{
    Sample sample{};
    auto const found{NonNull<Sample>::from(&sample)};
    CHECK(found.has_value());
    CHECK(found.value() == &sample);

    auto const refused{NonNull<Sample>::from(nullptr)};
    CHECK_FALSE(refused.has_value());
    CHECK(refused.error() == NullError::Null);
}

TEST_CASE("constructing a NonNull from null traps")
{
    CHECK(dreadstd_test::dies_by_signal([]() -> void
                                        { NonNull<u32> bad{nullptr}; }));
}
