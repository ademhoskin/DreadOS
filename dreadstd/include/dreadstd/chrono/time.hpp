#pragma once

/// @file time.hpp
/// @brief Integer nanoseconds, a distinct instant, and the monotonic-clock
/// policy.
///
/// `Duration` is a signed count of nanoseconds; `Instant` is a point on a
/// timeline whose origin is chosen by the clock that produced it. They are
/// separate types with no conversion between them, so adding a duration to a
/// duration and adding an instant to a duration cannot be confused at a call
/// site: only `checked_add(Instant, Duration)` produces an instant.
///
/// **Checked, not saturating.** An arithmetic overflow returns
/// `ArithmeticError::Overflow` rather than clamping. A saturated deadline is a
/// value that looks meaningful and is wrong -- a task that wanted to sleep for
/// a year and got the maximum duration wakes at a time it never asked for --
/// whereas a `Result` forces the call site to decide, which is what a timeout
/// computation needs.
///
/// **The clock is a policy, not a type here.** A monotonic clock cannot be read
/// without hardware, so this header defines the `Clock` concept: a
/// `const`-callable `now()` that is `noexcept` and returns an `Instant`. The
/// kernel supplies the implementation. Nothing in this header reads time.
///
/// @unc A clock that goes backwards, a wall-clock date, and a
/// `Duration` whose unit the caller got wrong: none is caught. The `Clock`
/// concept checks the shape of `now()`, not that it is monotonic, and a clock
/// that steps backwards simply makes `duration_between` negative, which is a
/// valid `Duration`. `Instant::from_nanos` and `Duration(i64)` accept any word,
/// so an origin is whatever the clock chose and two instants from different
/// clocks are not comparable in any meaningful sense -- nothing carries the
/// clock's identity. There is no calendar, no time zone and no sub-nanosecond
/// resolution.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::chrono
{
using dreadstd::core::ArithmeticError;
using dreadstd::core::Result;
using dreadstd::core::checked_add;
using dreadstd::core::checked_sub;
using dreadstd::core::detail::is_same_v;
using dreadstd::core::detail::remove_cv_t;
using dreadstd::core::i64;
/// A signed length of time, counted in nanoseconds.
///
/// The range is the range of `i64` nanoseconds, about 292 years either way. A
/// negative duration is a duration in the past, which `duration_between` relies
/// on.
class Duration
{
public:
    /// Nanoseconds in one second.
    static constexpr i64 k_nanos_per_second{1'000'000'000};

    /// Nanoseconds in one millisecond.
    static constexpr i64 k_nanos_per_millisecond{1'000'000};

    /// Nanoseconds in one microsecond.
    static constexpr i64 k_nanos_per_microsecond{1000};

    /// A zero duration.
    constexpr Duration() noexcept = default;

    /// Adopts a nanosecond count.
    ///
    /// @param nanos the count; negative is a duration before the reference
    /// point
    explicit constexpr Duration(i64 nanos) noexcept : m_nanos{nanos}
    {
    }

    /// Scales a microsecond count to nanoseconds.
    ///
    /// @param micros the count, negative for a past duration
    /// @return the duration, or `ArithmeticError::Overflow` when the scaled
    /// count does not fit in `i64`
    [[nodiscard]] static constexpr auto from_micros(i64 micros) noexcept;

    /// Scales a millisecond count to nanoseconds.
    ///
    /// @param millis the count, negative for a past duration
    /// @return the duration, or `ArithmeticError::Overflow` when the scaled
    /// count does not fit in `i64`
    [[nodiscard]] static constexpr auto from_millis(i64 millis) noexcept;

    /// Scales a second count to nanoseconds.
    ///
    /// @param seconds the count, negative for a past duration
    /// @return the duration, or `ArithmeticError::Overflow` when the scaled
    /// count does not fit in `i64`
    [[nodiscard]] static constexpr auto from_seconds(i64 seconds) noexcept;

    /// @return the nanosecond count
    [[nodiscard]] constexpr auto nanos() const noexcept -> i64
    {
        return m_nanos;
    }

    /// @return whether the duration is exactly zero
    [[nodiscard]] constexpr auto is_zero() const noexcept -> bool
    {
        return m_nanos == 0;
    }

private:
    i64 m_nanos{};  ///< the duration in nanoseconds
};

namespace detail
{
/// Scales a count in some unit of nanoseconds to a `Duration`.
///
/// @param count the value in `unit` nanoseconds
/// @param unit the nanosecond scale
/// @return the scaled duration, or `ArithmeticError::Overflow`
/// @note Defined after `Duration`: `Result<Duration, ...>` needs a complete
/// payload, and a member's return type is formed where it is declared, inside
/// the still-incomplete class.
[[nodiscard]] constexpr auto scaled_duration(i64 count, i64 unit) noexcept
    -> Result<Duration, ArithmeticError>
{
    i64 nanos{};
    if (__builtin_mul_overflow(count, unit, &nanos))
    {
        return Result<Duration, ArithmeticError>::err(
            ArithmeticError::Overflow);
    }
    return Result<Duration, ArithmeticError>::ok(Duration{nanos});
}
}  // namespace detail

[[nodiscard]] constexpr auto Duration::from_micros(i64 micros) noexcept
{
    return detail::scaled_duration(micros, k_nanos_per_microsecond);
}

[[nodiscard]] constexpr auto Duration::from_millis(i64 millis) noexcept
{
    return detail::scaled_duration(millis, k_nanos_per_millisecond);
}

[[nodiscard]] constexpr auto Duration::from_seconds(i64 seconds) noexcept
{
    return detail::scaled_duration(seconds, k_nanos_per_second);
}

/// A point on a monotonic timeline.
///
/// The origin is the clock's choice: an `Instant` names a reading, not a date.
/// Two instants are comparable only when the same clock produced them.
class Instant
{
public:
    /// The origin of the timeline, as the clock numbers it.
    constexpr Instant() noexcept = default;

    /// Adopts a clock reading.
    ///
    /// @param nanos the reading, in the clock's nanosecond units
    /// @return the instant naming that reading
    [[nodiscard]] static constexpr auto from_nanos(i64 nanos) noexcept
        -> Instant
    {
        Instant instant{};
        instant.m_nanos = nanos;
        return instant;
    }

    /// @return the clock reading this instant names
    [[nodiscard]] constexpr auto nanos() const noexcept -> i64
    {
        return m_nanos;
    }

private:
    i64 m_nanos{};  ///< the raw clock reading
};

/// Adds two durations.
///
/// @param lhs the left duration
/// @param rhs the right duration
/// @return the sum, or `ArithmeticError::Overflow` when it does not fit
[[nodiscard]] constexpr auto checked_add(Duration lhs, Duration rhs) noexcept
    -> Result<Duration, ArithmeticError>
{
    i64 nanos{};
    if (__builtin_add_overflow(lhs.nanos(), rhs.nanos(), &nanos))
    {
        return Result<Duration, ArithmeticError>::err(
            ArithmeticError::Overflow);
    }
    return Result<Duration, ArithmeticError>::ok(Duration{nanos});
}

/// Subtracts one duration from another.
///
/// @param lhs the duration being subtracted from
/// @param rhs the duration to subtract
/// @return the difference, or `ArithmeticError::Overflow` when it does not fit
[[nodiscard]] constexpr auto checked_sub(Duration lhs, Duration rhs) noexcept
    -> Result<Duration, ArithmeticError>
{
    i64 nanos{};
    if (__builtin_sub_overflow(lhs.nanos(), rhs.nanos(), &nanos))
    {
        return Result<Duration, ArithmeticError>::err(
            ArithmeticError::Overflow);
    }
    return Result<Duration, ArithmeticError>::ok(Duration{nanos});
}

/// Negates a duration.
///
/// @param value the duration to negate
/// @return `-value`, or `ArithmeticError::Overflow` for the most negative
/// duration, whose negation is not representable
[[nodiscard]] constexpr auto checked_neg(Duration value) noexcept
    -> Result<Duration, ArithmeticError>
{
    i64 nanos{};
    if (__builtin_sub_overflow(i64{0}, value.nanos(), &nanos))
    {
        return Result<Duration, ArithmeticError>::err(
            ArithmeticError::Overflow);
    }
    return Result<Duration, ArithmeticError>::ok(Duration{nanos});
}

/// Moves an instant by a duration.
///
/// @param instant the starting instant
/// @param delta the duration to add; negative moves backwards
/// @return the resulting instant, or `ArithmeticError::Overflow` when the
/// reading does not fit
[[nodiscard]] constexpr auto checked_add(Instant instant,
                                         Duration delta) noexcept
    -> Result<Instant, ArithmeticError>
{
    i64 nanos{};
    if (__builtin_add_overflow(instant.nanos(), delta.nanos(), &nanos))
    {
        return Result<Instant, ArithmeticError>::err(ArithmeticError::Overflow);
    }
    return Result<Instant, ArithmeticError>::ok(Instant::from_nanos(nanos));
}

/// Moves an instant backwards by a duration.
///
/// @param instant the starting instant
/// @param delta the duration to subtract; negative moves forwards
/// @return the resulting instant, or `ArithmeticError::Overflow` when the
/// reading does not fit
[[nodiscard]] constexpr auto checked_sub(Instant instant,
                                         Duration delta) noexcept
    -> Result<Instant, ArithmeticError>
{
    i64 nanos{};
    if (__builtin_sub_overflow(instant.nanos(), delta.nanos(), &nanos))
    {
        return Result<Instant, ArithmeticError>::err(ArithmeticError::Overflow);
    }
    return Result<Instant, ArithmeticError>::ok(Instant::from_nanos(nanos));
}

/// The duration from `from` to `to`.
///
/// @param from the earlier reading
/// @param to the later reading
/// @return `to - from`; negative when `to` is before `from`, which a monotonic
/// clock should not produce but the type permits
/// @note No `operator-` on `Instant`: a difference of instants is a
/// `Duration`, and naming the operation stops it from being read as a
/// difference of durations.
[[nodiscard]] constexpr auto duration_between(Instant from, Instant to) noexcept
    -> Result<Duration, ArithmeticError>
{
    i64 nanos{};
    if (__builtin_sub_overflow(to.nanos(), from.nanos(), &nanos))
    {
        return Result<Duration, ArithmeticError>::err(
            ArithmeticError::Overflow);
    }
    return Result<Duration, ArithmeticError>::ok(Duration{nanos});
}

/// @param lhs the left duration
/// @param rhs the right duration
/// @return whether they are the same length
[[nodiscard]] constexpr auto operator==(Duration lhs, Duration rhs) noexcept
    -> bool
{
    return lhs.nanos() == rhs.nanos();
}

/// @param lhs the left duration
/// @param rhs the right duration
/// @return whether they are different lengths
[[nodiscard]] constexpr auto operator!=(Duration lhs, Duration rhs) noexcept
    -> bool
{
    return lhs.nanos() != rhs.nanos();
}

/// @param lhs the left duration
/// @param rhs the right duration
/// @return whether `lhs` is shorter than `rhs`
[[nodiscard]] constexpr auto operator<(Duration lhs, Duration rhs) noexcept
    -> bool
{
    return lhs.nanos() < rhs.nanos();
}

/// @param lhs the left duration
/// @param rhs the right duration
/// @return whether `lhs` is no longer than `rhs`
[[nodiscard]] constexpr auto operator<=(Duration lhs, Duration rhs) noexcept
    -> bool
{
    return lhs.nanos() <= rhs.nanos();
}

/// @param lhs the left duration
/// @param rhs the right duration
/// @return whether `lhs` is longer than `rhs`
[[nodiscard]] constexpr auto operator>(Duration lhs, Duration rhs) noexcept
    -> bool
{
    return lhs.nanos() > rhs.nanos();
}

/// @param lhs the left duration
/// @param rhs the right duration
/// @return whether `lhs` is no shorter than `rhs`
[[nodiscard]] constexpr auto operator>=(Duration lhs, Duration rhs) noexcept
    -> bool
{
    return lhs.nanos() >= rhs.nanos();
}

/// @param lhs the left instant
/// @param rhs the right instant
/// @return whether they name the same reading
[[nodiscard]] constexpr auto operator==(Instant lhs, Instant rhs) noexcept
    -> bool
{
    return lhs.nanos() == rhs.nanos();
}

/// @param lhs the left instant
/// @param rhs the right instant
/// @return whether they name different readings
[[nodiscard]] constexpr auto operator!=(Instant lhs, Instant rhs) noexcept
    -> bool
{
    return lhs.nanos() != rhs.nanos();
}

/// @param lhs the left instant
/// @param rhs the right instant
/// @return whether `lhs` is earlier than `rhs`
[[nodiscard]] constexpr auto operator<(Instant lhs, Instant rhs) noexcept
    -> bool
{
    return lhs.nanos() < rhs.nanos();
}

/// @param lhs the left instant
/// @param rhs the right instant
/// @return whether `lhs` is no later than `rhs`
[[nodiscard]] constexpr auto operator<=(Instant lhs, Instant rhs) noexcept
    -> bool
{
    return lhs.nanos() <= rhs.nanos();
}

/// @param lhs the left instant
/// @param rhs the right instant
/// @return whether `lhs` is later than `rhs`
[[nodiscard]] constexpr auto operator>(Instant lhs, Instant rhs) noexcept
    -> bool
{
    return lhs.nanos() > rhs.nanos();
}

/// @param lhs the left instant
/// @param rhs the right instant
/// @return whether `lhs` is no earlier than `rhs`
[[nodiscard]] constexpr auto operator>=(Instant lhs, Instant rhs) noexcept
    -> bool
{
    return lhs.nanos() >= rhs.nanos();
}

/// A monotonic clock: the platform hands one to the library, the library never
/// reads one.
///
/// `now()` is required to be `const`-callable and `noexcept`: a clock that can
/// fail has no error channel here, because a timer read is a register read and
/// not a fallible operation. The type may be stateless or carry the hardware's
/// parameters.
///
/// @tparam C the candidate clock type
template<typename C>
concept Clock = requires(C const& clock) {
    { clock.now() } noexcept;
    requires is_same_v<remove_cv_t<decltype(clock.now())>, Instant>;
};
}  // namespace dreadstd::chrono
