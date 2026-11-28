#pragma once

/// @file math.hpp
/// @brief Integer division rounding up, `gcd`, integer square root, and Q1616 fixed point.
///
/// The integer helpers are `constexpr`, take an `UnsignedInteger`, and use no floating point: a
/// kernel built with `-mgeneral-regs-only` has no FPU to fall back on, so a `float` anywhere in
/// this header would fail that gate rather than silently becoming a library call.
///
/// **`div_ceil` never computes `a + b - 1`.** That spelling overflows for a dividend near the top
/// of its type; the quotient and remainder form cannot, because the quotient is at most `a`.
///
/// **`isqrt` is integer Newton.** The initial guess is `value / 2 + 1` and the iteration stops when
/// the next guess is no smaller than the current one, which makes the result the floor of the exact
/// square root. The intermediate `x + value / x` is bounded by roughly `2 * sqrt(value)`, so it
/// cannot overflow for any `UnsignedInteger`.
///
/// **`Q1616` is a signed 32-bit fixed-point number** with 16 fractional bits: the raw value is
/// `whole * 65536 + fraction`. Construction from a raw word is exact; the arithmetic operations are
/// checked and return a `Result`, because a product is computed at 64-bit width before it is
/// narrowed back to 32 and that narrowing can lose the value.
///
/// @unc A zero divisor handed to `div_ceil` or
/// `Q1616::checked_div`: both trap through `contract_violation()`, which is a
/// programmer error and not a value the return type can carry. `Q1616`
/// multiplication and division truncate toward zero: the exact result of
/// `from_raw(1) * from_raw(1)` is `1/65536`, and it becomes `0`, so repeated
/// multiplication loses the low bits by design and nothing here rounds or
/// reports the loss. `whole()` truncates toward zero too, so it is not `floor`
/// for a negative value. `isqrt` is exact for the full width of `T`, but a
/// caller that widens the result back is responsible for the widening. Nothing
/// here saturates: overflow is a `Result`, never a clamped value.

#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/detail/limits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
using dreadstd::core::detail::max_value;
using dreadstd::core::detail::min_value;
/// Divides `dividend` by `divisor`, rounding a nonzero remainder up.
///
/// @tparam T an unsigned integer type; both operands are the same type
/// @param dividend the number being divided
/// @param divisor the number to divide by
/// @return the least `q` with `q * divisor >= dividend`
/// @pre `divisor != 0`; a zero divisor traps through `contract_violation()`
/// @note Cannot overflow: the result is `dividend / divisor` plus at most one,
/// and the quotient is at most `dividend` whenever `divisor` is at least one.
template<UnsignedInteger T>
[[nodiscard]] constexpr auto div_ceil(T dividend, T divisor) noexcept -> T
{
    if (divisor == T{})
    {
        contract_violation();
    }
    T const quotient  = static_cast<T>(dividend / divisor);
    T const remainder = static_cast<T>(dividend % divisor);
    return remainder == T{} ? quotient : static_cast<T>(quotient + T{1});
}

/// The greatest common divisor of `a` and `b`.
///
/// @tparam T an unsigned integer type; both operands are the same type
/// @param a the first value
/// @param b the second value
/// @return the largest `d` that divides both
/// @note `gcd(0, 0)` is `0`, the convention that makes it the identity of the
/// operation. Euclid's algorithm on unsigned values: every remainder is smaller
/// than the divisor, so the loop always terminates.
template<UnsignedInteger T> [[nodiscard]] constexpr auto gcd(T a, T b) noexcept -> T
{
    while (b != T{})
    {
        T const remainder = static_cast<T>(a % b);
        a                 = b;
        b                 = remainder;
    }
    return a;
}

/// The integer square root of `value`: the floor of its exact square root.
///
/// @tparam T an unsigned integer type
/// @param value the value to take the root of
/// @return the largest `r` with `r * r <= value`
/// @note Integer Newton iteration, no floating point and no division by zero:
/// the guess starts at `value / 2 + 1`, which is at least one for any value
/// above one, and `value` is handled by the `value < 2` case before the loop.
template<UnsignedInteger T> [[nodiscard]] constexpr auto isqrt(T value) noexcept -> T
{
    if (value < T{2})
    {
        return value;
    }
    T current = static_cast<T>(value / T{2} + T{1});
    T next    = static_cast<T>((current + static_cast<T>(value / current)) / T{2});
    while (next < current)
    {
        current = next;
        next    = static_cast<T>((current + static_cast<T>(value / current)) / T{2});
    }
    return current;
}

/// A signed Q1616 fixed-point number: 16 integer bits and 16 fractional bits.
///
/// The raw storage is an `i32` that names the value `raw / 65536`. The range is
/// therefore `[-32768, 32767.99998...]`, and the smallest step is `1/65536`.
/// Every member is `constexpr` and `noexcept`.
///
/// @note Not an aggregate and not convertible to or from an integer: `raw()`,
/// `whole()` and `from_raw()` are the named doors, so a raw word cannot be
/// mistaken for a value.
class Q1616
{
public:
    /// The number of fractional bits.
    static constexpr i32 k_fraction_bits = 16;

    /// The raw representation of `1`, which is `2^k_fraction_bits`.
    static constexpr i32 k_one = 1 << k_fraction_bits;

    /// Zero.
    constexpr Q1616() noexcept = default;

    /// Adopts a raw word as the value `raw / 65536`.
    ///
    /// @param raw the raw representation
    /// @return a fixed-point number with exactly that representation
    [[nodiscard]] static constexpr auto from_raw(i32 raw) noexcept -> Q1616
    {
        Q1616 value{};
        value.m_raw = raw;
        return value;
    }

    /// Converts a whole number, reporting one outside the Q1616 range.
    ///
    /// @param whole the integer value
    /// @return the fixed-point value, or `ArithmeticError::Overflow` when
    /// `whole` is outside `[-32768, 32767]`
    [[nodiscard]] static constexpr auto from_int(i32 whole) noexcept;

    /// @return the raw representation, `whole * 65536 + fraction`
    [[nodiscard]] constexpr auto raw() const noexcept -> i32
    {
        return m_raw;
    }

    /// @return the integer part, truncated toward zero
    [[nodiscard]] constexpr auto whole() const noexcept -> i32
    {
        return static_cast<i32>(m_raw / k_one);
    }

    /// @return the fractional part in raw units, in `[-65535, 65535]`, with the
    /// sign of the value
    [[nodiscard]] constexpr auto fraction() const noexcept -> i32
    {
        return static_cast<i32>(m_raw % k_one);
    }

    /// @param rhs the value to add
    /// @return the sum, or `ArithmeticError::Overflow` when it leaves the range
    [[nodiscard]] constexpr auto checked_add(Q1616 rhs) const noexcept;

    /// @param rhs the value to subtract
    /// @return the difference, or `ArithmeticError::Overflow` when it leaves the
    /// range
    [[nodiscard]] constexpr auto checked_sub(Q1616 rhs) const noexcept;

    /// @param rhs the value to multiply by
    /// @return the product truncated toward zero, or
    /// `ArithmeticError::Overflow` when its integer part does not fit
    /// @note The exact product is computed as a 64-bit raw word and then
    /// divided by `65536`, so the only loss is the fractional part below
    /// `1/65536`, which truncation discards.
    [[nodiscard]] constexpr auto checked_mul(Q1616 rhs) const noexcept;

    /// @param rhs the value to divide by
    /// @return the quotient truncated toward zero, or
    /// `ArithmeticError::Overflow` when it does not fit
    /// @pre `rhs.raw() != 0`; a zero divisor traps through
    /// `contract_violation()`
    /// @note The dividend is scaled to 64 bits before the division, so the
    /// quotient keeps its fractional bits; the remainder is discarded.
    [[nodiscard]] constexpr auto checked_div(Q1616 rhs) const noexcept;

    /// @param lhs the left value
    /// @param rhs the right value
    /// @return whether they name the same raw word
    [[nodiscard]] friend constexpr auto operator==(Q1616 lhs, Q1616 rhs) noexcept -> bool
    {
        return lhs.m_raw == rhs.m_raw;
    }

    /// @param lhs the left value
    /// @param rhs the right value
    /// @return whether they name different raw words
    [[nodiscard]] friend constexpr auto operator!=(Q1616 lhs, Q1616 rhs) noexcept -> bool
    {
        return lhs.m_raw != rhs.m_raw;
    }

    /// @param lhs the left value
    /// @param rhs the right value
    /// @return whether `lhs` is numerically less than `rhs`
    [[nodiscard]] friend constexpr auto operator<(Q1616 lhs, Q1616 rhs) noexcept -> bool
    {
        return lhs.m_raw < rhs.m_raw;
    }

    /// @param lhs the left value
    /// @param rhs the right value
    /// @return whether `lhs` is numerically less than or equal to `rhs`
    [[nodiscard]] friend constexpr auto operator<=(Q1616 lhs, Q1616 rhs) noexcept -> bool
    {
        return lhs.m_raw <= rhs.m_raw;
    }

    /// @param lhs the left value
    /// @param rhs the right value
    /// @return whether `lhs` is numerically greater than `rhs`
    [[nodiscard]] friend constexpr auto operator>(Q1616 lhs, Q1616 rhs) noexcept -> bool
    {
        return lhs.m_raw > rhs.m_raw;
    }

    /// @param lhs the left value
    /// @param rhs the right value
    /// @return whether `lhs` is numerically greater than or equal to `rhs`
    [[nodiscard]] friend constexpr auto operator>=(Q1616 lhs, Q1616 rhs) noexcept -> bool
    {
        return lhs.m_raw >= rhs.m_raw;
    }

private:
    i32 m_raw{};  ///< the value scaled by `k_one`
};

// The definitions are out of line because every one returns
// `Result<Q1616, ...>`, and that needs `Q1616` complete. A member's return
// type is formed where it is declared, inside the class, so the deduced-return
// declarations above are completed here.

[[nodiscard]] constexpr auto Q1616::from_int(i32 whole) noexcept
{
    i64 const scaled = static_cast<i64>(whole) * static_cast<i64>(k_one);
    if (scaled < static_cast<i64>(detail::min_value<i32>()) ||
        scaled > static_cast<i64>(detail::max_value<i32>()))
    {
        return Result<Q1616, ArithmeticError>::err(ArithmeticError::Overflow);
    }
    return Result<Q1616, ArithmeticError>::ok(from_raw(static_cast<i32>(scaled)));
}

[[nodiscard]] constexpr auto Q1616::checked_add(Q1616 rhs) const noexcept
{
    i32 raw{};
    if (__builtin_add_overflow(m_raw, rhs.m_raw, &raw))
    {
        return Result<Q1616, ArithmeticError>::err(ArithmeticError::Overflow);
    }
    return Result<Q1616, ArithmeticError>::ok(from_raw(raw));
}

[[nodiscard]] constexpr auto Q1616::checked_sub(Q1616 rhs) const noexcept
{
    i32 raw{};
    if (__builtin_sub_overflow(m_raw, rhs.m_raw, &raw))
    {
        return Result<Q1616, ArithmeticError>::err(ArithmeticError::Overflow);
    }
    return Result<Q1616, ArithmeticError>::ok(from_raw(raw));
}

[[nodiscard]] constexpr auto Q1616::checked_mul(Q1616 rhs) const noexcept
{
    i64 const product = static_cast<i64>(m_raw) * static_cast<i64>(rhs.m_raw);
    i64 const raw     = product / static_cast<i64>(k_one);
    if (raw < static_cast<i64>(detail::min_value<i32>()) ||
        raw > static_cast<i64>(detail::max_value<i32>()))
    {
        return Result<Q1616, ArithmeticError>::err(ArithmeticError::Overflow);
    }
    return Result<Q1616, ArithmeticError>::ok(from_raw(static_cast<i32>(raw)));
}

[[nodiscard]] constexpr auto Q1616::checked_div(Q1616 rhs) const noexcept
{
    if (rhs.m_raw == 0)
    {
        contract_violation();
    }
    i64 const scaled = static_cast<i64>(m_raw) * static_cast<i64>(k_one);
    i64 const raw    = scaled / static_cast<i64>(rhs.m_raw);
    if (raw < static_cast<i64>(detail::min_value<i32>()) ||
        raw > static_cast<i64>(detail::max_value<i32>()))
    {
        return Result<Q1616, ArithmeticError>::err(ArithmeticError::Overflow);
    }
    return Result<Q1616, ArithmeticError>::ok(from_raw(static_cast<i32>(raw)));
}
}  // namespace dreadstd::core
