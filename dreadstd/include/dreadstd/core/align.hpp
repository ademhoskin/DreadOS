#pragma once

/// @file align.hpp
/// @brief Power-of-two alignment and bit logarithms.
///
/// The alignment is a template parameter, not an argument, so `align_up<4096>(addr)` makes the
/// power-of-two requirement a `static_assert` and a wrong alignment fails to compile rather than
/// computing garbage. A run-time alignment needs a switch or a loop in the caller, which nothing
/// here needs yet.
///
/// Everything takes `UnsignedInteger`: a signed alignment rounds the wrong way, and negative
/// alignment has no meaning, so the signed types are refused.
///
/// @unc `align_up` has a precondition and does not check it:
/// `x <= max - (A - 1)`. The unchecked form is the hot path and must not carry
/// a branch; `checked_align_up` is the form for callers that cannot prove it.
/// Nothing here detects an alignment that is not a power of two at run time,
/// because no function takes one.

#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
namespace detail
{
/// @param a a candidate alignment
/// @return whether `a` is nonzero and a power of two
[[nodiscard]] constexpr auto is_pow2(usize a) noexcept -> bool
{
    return a != 0 && (a & (a - 1)) == 0;
}
}  // namespace detail

/// @param value the value to test
/// @return whether `value` is nonzero and has exactly one bit set
/// @note The type is unsigned, so `value - 1` cannot go negative; `0` is
/// excluded by the first test.
template<UnsignedInteger T> [[nodiscard]] constexpr auto is_power_of_two(T value) noexcept -> bool
{
    constexpr T zero{};
    return value != zero && (value & static_cast<T>(value - 1)) == zero;
}

/// Rounds `value` up to the next multiple of `A`.
///
/// @tparam A the alignment; a nonzero power of two, checked at compile time
/// @tparam T an unsigned integer type at least as wide as `A - 1`
/// @param value the value to round
/// @return the least multiple of `A` that is not less than `value`
/// @pre `value <= max(T) - (A - 1)`; a larger value cannot be rounded without
/// leaving the range of `T`
/// @note The precondition is not checked. Use `checked_align_up` when `value`
/// is not known to satisfy it.
template<usize A, UnsignedInteger T> [[nodiscard]] constexpr auto align_up(T value) noexcept -> T
{
    static_assert(detail::is_pow2(A), "A must be a nonzero power of two");
    static_assert(A - 1 <= static_cast<usize>(static_cast<T>(~T{0})),
                  "A - 1 must fit in T, or the mask truncates and every result is wrong");
    constexpr T mask = static_cast<T>(A - 1);
    return static_cast<T>((value + mask) & static_cast<T>(~mask));
}

/// Rounds `value` down to the previous multiple of `A`.
///
/// @tparam A the alignment; a nonzero power of two, checked at compile time
/// @tparam T an unsigned integer type at least as wide as `A - 1`
/// @param value the value to round
/// @return the greatest multiple of `A` that is not greater than `value`
/// @note Cannot overflow: rounding down never leaves the range of `T`.
template<usize A, UnsignedInteger T> [[nodiscard]] constexpr auto align_down(T value) noexcept -> T
{
    static_assert(detail::is_pow2(A), "A must be a nonzero power of two");
    static_assert(A - 1 <= static_cast<usize>(static_cast<T>(~T{0})),
                  "A - 1 must fit in T, or the mask truncates and every result is wrong");
    constexpr T mask = static_cast<T>(A - 1);
    return static_cast<T>(value & static_cast<T>(~mask));
}

/// @tparam A the alignment; a nonzero power of two, checked at compile time
/// @tparam T an unsigned integer type at least as wide as `A - 1`
/// @param value the value to test
/// @return whether `value` is a multiple of `A`
template<usize A, UnsignedInteger T>
[[nodiscard]] constexpr auto is_aligned(T value) noexcept -> bool
{
    static_assert(detail::is_pow2(A), "A must be a nonzero power of two");
    static_assert(A - 1 <= static_cast<usize>(static_cast<T>(~T{0})),
                  "A - 1 must fit in T, or the mask truncates and every result is wrong");
    constexpr T mask = static_cast<T>(A - 1);
    return static_cast<T>(value & mask) == T{};
}

/// @param value the value to measure
/// @return the number of bits needed to represent `value`; `0` for `0`
template<UnsignedInteger T> [[nodiscard]] constexpr auto bit_width(T value) noexcept -> T
{
    T width{};
    while (value != T{})
    {
        value = static_cast<T>(value >> 1);
        width = static_cast<T>(width + 1);
    }
    return width;
}

/// @param value the value whose logarithm is wanted
/// @return the largest `k` with `2^k <= value`; `0` when `value` is 0 or 1
/// @note `log2_floor(0)` is defined as 0 rather than left undefined: no bit is
/// set, and 0 is the value that lets a shift loop terminate without a branch.
/// `bit_width(0) == 0` is how a caller tells "zero" from "one".
template<UnsignedInteger T> [[nodiscard]] constexpr auto log2_floor(T value) noexcept -> T
{
    return value == T{} ? T{} : static_cast<T>(bit_width(value) - 1);
}

/// @param value the value whose logarithm is wanted
/// @return the smallest `k` with `2^k >= value`; `0` when `value` is 0 or 1
/// @note For `value > 1` this is `bit_width(value - 1)`, which is why the
/// result never overflows `T` even when `2^floor(log2(value))` is the top bit.
template<UnsignedInteger T> [[nodiscard]] constexpr auto log2_ceil(T value) noexcept -> T
{
    return value <= T{1} ? T{} : bit_width(static_cast<T>(value - 1));
}

/// Rounds `value` up to the next multiple of `A`, reporting overflow.
///
/// @tparam A the alignment; a nonzero power of two, checked at compile time
/// @tparam T an unsigned integer type at least as wide as `A - 1`
/// @param value the value to round
/// @return the least multiple of `A` that is not less than `value`, or
/// `ArithmeticError::Overflow` when that multiple is not representable in `T`
/// @note This is `align_up` with the precondition turned into a value, for
/// callers whose input comes from outside the program.
template<usize A, UnsignedInteger T>
[[nodiscard]] constexpr auto checked_align_up(T value) noexcept -> Result<T, ArithmeticError>
{
    static_assert(detail::is_pow2(A), "A must be a nonzero power of two");
    static_assert(A - 1 <= static_cast<usize>(static_cast<T>(~T{0})),
                  "A - 1 must fit in T, or the mask truncates and every result is wrong");
    constexpr T mask = static_cast<T>(A - 1);
    constexpr T max  = static_cast<T>(~T{});
    if (value > static_cast<T>(max - mask))
    {
        return Result<T, ArithmeticError>::err(ArithmeticError::Overflow);
    }
    return Result<T, ArithmeticError>::ok(align_up<A>(value));
}
}  // namespace dreadstd::core
