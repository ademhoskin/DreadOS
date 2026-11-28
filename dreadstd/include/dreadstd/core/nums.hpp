#pragma once

/// @file nums.hpp
/// @brief Integer widths, checked arithmetic, and wrapping arithmetic.
///
/// The widths are the compiler's own types. `checked_*` returns a `Result` and refuses a value that
/// does not fit; `wrapping_*` returns a `T` and is defined to wrap. Later headers reach for one of
/// these six rather than a bare `+`.
///
/// **Deliberately not here:** alignment and logarithms (`align.hpp`), non-zero wrappers
/// (`nonzero.hpp`), and the error type, which belongs to `Result`.
///
/// - `constexpr` wherever allowed, so a checked operation can be a `static_assert` and a wrapping
/// one a table entry.
///
/// - No `<cstdint>`/`<cstddef>`: `__UINT8_TYPE__`, `__SIZE_TYPE__` and friends spell the same types
/// without a header and survive `-nostdinc++`.
///
/// - No allocation and no exceptions. No undefined behaviour on overflow: an operation that cannot
/// represent its result reports it, and never computes the wrapped value to inspect a flag, because
/// that computation is the UB being avoided.
///
/// - Wrapping is named: `wrapping_add` for a caller who wants wraparound; accidental wraparound has
/// no name here.
///
/// @unc Mixed operand types — `checked_add(u8{1}, 1)` fails
/// deduction, because `T` cannot be `u8` and `int` at once — and the character
/// types, which are outside `Integer`. What does get through is the explicit
/// template argument: `checked_add<u8>(x, 300)` converts `300` to `u8` before
/// the call, so that conversion is the caller's assertion, not a checked one.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
using dreadstd::core::detail::is_integral_v;
using dreadstd::core::detail::is_same_v;
using dreadstd::core::detail::is_unsigned_v;
/// The error arm of every checked operation.
///
/// One value, because an arithmetic operation given two values of `T` has
/// exactly one way to fail: the mathematical result is not representable in
/// `T`. A second enumerator would invite a caller to switch on a case that
/// cannot occur.
enum class ArithmeticError : u8
{
    Overflow  ///< the exact result is outside the range of `T`
};

/// An integer type this header will do arithmetic on.
///
/// Not `std::integral`: that accepts `char`, whose signedness is
/// implementation-defined, so `checked_add('a', 1)` would compile and change
/// meaning between platforms. The character types are code units, not values,
/// and `bool` has no meaningful arithmetic.
///
/// @tparam T the candidate type
template<typename T>
concept Integer = is_integral_v<T> &&
                  !is_same_v<T, bool> &&
                  !is_same_v<T, char> &&
                  !is_same_v<T, wchar_t> &&
                  !is_same_v<T, char8_t> &&
                  !is_same_v<T, char16_t> &&
                  !is_same_v<T, char32_t>;

/// An integer type that cannot represent a negative value.
///
/// Alignment, sizes, addresses, and indices are all this. The signedness test
/// runs after the exclusions in `Integer`, because `bool` is unsigned and
/// `char`'s signedness is the target's choice.
///
/// @tparam T the candidate type
template<typename T>
concept UnsignedInteger = Integer<T> && is_unsigned_v<T>;

/// Adds two values, reporting overflow instead of wrapping.
///
/// @tparam T an `Integer` type; both operands are the same type
/// @param a the left operand
/// @param b the right operand
/// @return the sum, or `ArithmeticError::Overflow` when the mathematical result
/// is not representable in `T`
/// @note Never undefined: the overflow is detected, not caused.
/// @note Operand types must match. `checked_add(u8{1}, 1)` does not compile;
/// `checked_add<u8>(x, 300)` does, because the explicit argument makes the
/// conversion the caller's assertion.
template<Integer T>
[[nodiscard]] constexpr auto checked_add(T a, T b) noexcept -> Result<T, ArithmeticError>
{
    T result{};
    if (__builtin_add_overflow(a, b, &result))
    {
        return Result<T, ArithmeticError>::err(ArithmeticError::Overflow);
    }
    return Result<T, ArithmeticError>::ok(result);
}

/// Subtracts `b` from `a`, reporting overflow instead of wrapping.
///
/// @tparam T an `Integer` type; both operands are the same type
/// @param a the left operand
/// @param b the right operand
/// @return the difference, or `ArithmeticError::Overflow` when the
/// mathematical result is not representable in `T`
/// @note Never undefined; the underflow is detected, not caused.
template<Integer T>
[[nodiscard]] constexpr auto checked_sub(T a, T b) noexcept -> Result<T, ArithmeticError>
{
    T result{};
    if (__builtin_sub_overflow(a, b, &result))
    {
        return Result<T, ArithmeticError>::err(ArithmeticError::Overflow);
    }
    return Result<T, ArithmeticError>::ok(result);
}

/// Multiplies two values, reporting overflow instead of wrapping.
///
/// @tparam T an `Integer` type; both operands are the same type
/// @param a the left operand
/// @param b the right operand
/// @return the product, or `ArithmeticError::Overflow` when the mathematical
/// result is not representable in `T`
/// @note Never undefined; the overflow is detected, not caused.
template<Integer T>
[[nodiscard]] constexpr auto checked_mul(T a, T b) noexcept -> Result<T, ArithmeticError>
{
    T result{};
    if (__builtin_mul_overflow(a, b, &result))
    {
        return Result<T, ArithmeticError>::err(ArithmeticError::Overflow);
    }
    return Result<T, ArithmeticError>::ok(result);
}

/// Adds two values with wraparound, defined as the two's-complement result.
///
/// @tparam T an `Integer` type; both operands are the same type
/// @param a the left operand
/// @param b the right operand
/// @return the wrapped sum
template<Integer T> [[nodiscard]] constexpr auto wrapping_add(T a, T b) noexcept -> T
{
    T result{};
    __builtin_add_overflow(a, b, &result);
    return result;
}

/// Subtracts with wraparound, defined as the two's-complement result.
///
/// @tparam T an `Integer` type; both operands are the same type
/// @param a the left operand
/// @param b the right operand
/// @return the wrapped difference
template<Integer T> [[nodiscard]] constexpr auto wrapping_sub(T a, T b) noexcept -> T
{
    T result{};
    __builtin_sub_overflow(a, b, &result);
    return result;
}

/// Multiplies with wraparound, defined as the two's-complement result.
///
/// @tparam T an `Integer` type; both operands are the same type
/// @param a the left operand
/// @param b the right operand
/// @return the wrapped product
template<Integer T> [[nodiscard]] constexpr auto wrapping_mul(T a, T b) noexcept -> T
{
    T result{};
    __builtin_mul_overflow(a, b, &result);
    return result;
}
}  // namespace dreadstd::core
