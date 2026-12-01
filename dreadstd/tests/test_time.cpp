// Tests for dreadstd::chrono::time -- Duration, Instant and the Clock policy.
//
// The compile-time half pins the semantics the header states: a nanosecond is
// the unit, every fallible operation is a Result, and an Instant and a Duration
// cannot be confused. The runtime cases exercise the same surface on values
// that did not come from a literal, including the arithmetic that a timeout
// path performs.

#include <dreadstd/chrono/time.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/widths.hpp>

#include <doctest/doctest.h>

using dreadstd::core::checked_add;
using dreadstd::chrono::checked_neg;
using dreadstd::core::checked_sub;
using dreadstd::chrono::Clock;
using dreadstd::chrono::Duration;
using dreadstd::chrono::duration_between;
using dreadstd::core::i64;
using dreadstd::chrono::Instant;
using dreadstd::core::Result;

namespace
{
constexpr i64 I64_MAX{0x7FFFFFFFFFFFFFFF};
constexpr i64 I64_MIN{-I64_MAX - 1};

/// A test clock: stateless, noexcept, returns an Instant. This is the shape the
/// kernel supplies.
struct TestClock
{
    [[nodiscard]] auto now() const noexcept -> Instant
    {
        return Instant::from_nanos(42);
    }
};

/// A clock whose `now()` returns the wrong type: refused.
struct WrongReturnClock
{
    [[nodiscard]] auto now() const noexcept -> Duration
    {
        return Duration{};
    }
};

/// A clock whose `now()` is not `noexcept`: refused.
struct FallibleClock
{
    [[nodiscard]] auto now() const -> Instant
    {
        return Instant{};
    }
};

/// A clock with no `now()` at all: refused.
struct NotAClock
{
    [[nodiscard]] auto reading() const noexcept -> Instant
    {
        return Instant{};
    }
};

/// Tests whether `To` can be explicitly constructed from `From`; dependent, so
/// a failure is a substitution failure rather than a hard error.
template<typename From, typename To>
concept ConstructibleFrom = requires(From value) { To{value}; };

/// Accepts a `To`, so a call proves an implicit conversion from `From`.
template<typename To> auto accept(To value) -> void;

/// Tests whether `From` converts implicitly to `To`.
template<typename From, typename To>
concept ImplicitlyConvertsTo = requires(From value) { accept<To>(value); };
}  // namespace

// ---------------------------------------------------------------------------
// Duration: the unit, the conversions, and what overflows
// ---------------------------------------------------------------------------

static_assert(Duration{}.is_zero(), "default construction is zero");
static_assert(Duration{}.nanos() == 0);
static_assert(Duration{5}.nanos() == 5, "the constructor takes nanoseconds");
static_assert(!Duration{-1}.is_zero(), "a negative duration is not zero");

static_assert(Duration::from_micros(1).value().nanos() == 1000);
static_assert(Duration::from_millis(1).value().nanos() == 1'000'000);
static_assert(Duration::from_seconds(1).value().nanos() == 1'000'000'000);
static_assert(Duration::from_seconds(-2).value().nanos() == -2'000'000'000);

static_assert(Duration::from_seconds(I64_MAX).has_value() == false,
              "the scale overflows");
static_assert(Duration::from_seconds(I64_MIN).has_value() == false,
              "in both directions");
static_assert(Duration::from_millis(I64_MAX).has_value() == false);
static_assert(Duration::from_micros(I64_MAX).has_value() == false);

// ---------------------------------------------------------------------------
// Checked arithmetic: overflow is a value, never a clamp
// ---------------------------------------------------------------------------

static_assert(checked_add(Duration{2}, Duration{3}).value().nanos() == 5);
static_assert(checked_sub(Duration{2}, Duration{3}).value().nanos() == -1);
static_assert(checked_add(Duration{I64_MAX}, Duration{1}).has_value() == false);
static_assert(checked_sub(Duration{I64_MIN}, Duration{1}).has_value() == false);
static_assert(checked_neg(Duration{5}).value().nanos() == -5);
static_assert(checked_neg(Duration{I64_MIN}).has_value() == false,
              "the negation of the minimum is not representable");
static_assert(checked_neg(Duration{0}).value().is_zero());

// ---------------------------------------------------------------------------
// Instant: a distinct type, with no silent door to or from Duration
// ---------------------------------------------------------------------------

static_assert(Instant{}.nanos() == 0, "default construction is the origin");
static_assert(Instant::from_nanos(7).nanos() == 7);

static_assert(!ConstructibleFrom<Duration, Instant>,
              "a duration is not an instant");
static_assert(!ConstructibleFrom<Instant, Duration>,
              "and an instant is not a duration");
static_assert(!ImplicitlyConvertsTo<Duration, Instant>,
              "no implicit widening either");
static_assert(!ImplicitlyConvertsTo<Instant, Duration>, "nor narrowing");
static_assert(ImplicitlyConvertsTo<Instant, Instant>,
              "an instant converts to itself");
static_assert(!ImplicitlyConvertsTo<i64, Duration>,
              "the nanosecond constructor is explicit");

static_assert(
    checked_add(Instant::from_nanos(10), Duration{5}).value().nanos() == 15,
    "an instant plus a duration is an instant");
static_assert(
    checked_sub(Instant::from_nanos(10), Duration{5}).value().nanos() == 5);
static_assert(checked_add(Instant::from_nanos(I64_MAX), Duration{1})
                  .has_value() == false);

static_assert(duration_between(Instant::from_nanos(100),
                               Instant::from_nanos(250))
                  .value()
                  .nanos() == 150);
static_assert(
    duration_between(Instant::from_nanos(250), Instant::from_nanos(100))
            .value()
            .nanos() == -150,
    "a backwards clock gives a negative duration, which is still a Duration");
static_assert(duration_between(Instant{}, Instant{}).value().is_zero());

// ---------------------------------------------------------------------------
// Comparisons
// ---------------------------------------------------------------------------

static_assert(Duration{1} == Duration{1});
static_assert(Duration{1} != Duration{2});
static_assert(Duration{1} < Duration{2});
static_assert(Duration{1} <= Duration{1});
static_assert(Duration{2} > Duration{1});
static_assert(Duration{2} >= Duration{2});
static_assert(Duration{-1} < Duration{0});

static_assert(Instant::from_nanos(1) == Instant::from_nanos(1));
static_assert(Instant::from_nanos(1) != Instant::from_nanos(2));
static_assert(Instant::from_nanos(1) < Instant::from_nanos(2));
static_assert(Instant::from_nanos(1) <= Instant::from_nanos(1));
static_assert(Instant::from_nanos(2) > Instant::from_nanos(1));
static_assert(Instant::from_nanos(2) >= Instant::from_nanos(2));

// ---------------------------------------------------------------------------
// Clock: the policy, not the implementation
// ---------------------------------------------------------------------------

static_assert(Clock<TestClock>,
              "a const noexcept now() returning Instant is a clock");
static_assert(!Clock<WrongReturnClock>, "a now() returning a Duration is not");
static_assert(!Clock<FallibleClock>,
              "a now() that can fail has no error channel here");
static_assert(!Clock<NotAClock>, "a clock has to be readable");
static_assert(!Clock<int>, "an integer is not a clock");

// ---------------------------------------------------------------------------
// The run-time half
// ---------------------------------------------------------------------------

TEST_CASE("durations and instants behave the same on a run-time value")
{
    using dreadstd::core::ArithmeticError;

    i64 const millis{1500};

    auto const duration{Duration::from_millis(millis)};
    REQUIRE(duration.has_value());
    CHECK(duration.value().nanos() == 1'500'000'000);

    auto const later{checked_add(Instant::from_nanos(1000), duration.value())};
    REQUIRE(later.has_value());
    CHECK(later.value().nanos() == 1'500'001'000);

    auto const elapsed{
        duration_between(Instant::from_nanos(1000), later.value())};
    REQUIRE(elapsed.has_value());
    CHECK(elapsed.value().nanos() == 1'500'000'000);

    auto const overflowed{checked_add(Duration{I64_MAX}, Duration{1})};
    CHECK_FALSE(overflowed.has_value());
    CHECK(overflowed.error() == ArithmeticError::Overflow);
}

TEST_CASE("the clock concept accepts the kernel's shape")
{
    TestClock const clock;

    CHECK(clock.now().nanos() == 42);
}
