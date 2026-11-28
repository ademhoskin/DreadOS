#pragma once

/// @file bit.hpp
/// @brief Population count, bit scans and rotation over any unsigned integer.
///
/// The half of the bit operations `align.hpp` does not carry. `bit_width`, `log2_floor` and
/// `log2_ceil` answer "how many bits does this value need" from below, and they live there; this
/// header counts the set bits, finds the first set bit from either end, and rotates a word.
///
/// **Zero is defined, not undefined.** `clz(0)` and `ctz(0)` return the width of `T` in bits. No
/// bit is set, so there is no first set bit, and the width is the one answer that keeps two
/// identities true at zero as well as everywhere else: `bit_width(value) + clz(value) == width`,
/// and `value == 0` exactly when `clz(value) == width`. A caller that wants "there is no set bit"
/// tests for that, which is the same test.
///
/// **A rotate count is taken modulo the width.** `rotl<T>(value, 0)` and `rotl<T>(value, width)`
/// are both `value`, and a count above the width rotates by its remainder, so no count is an
/// undefined shift. `rotl` and `rotr` are inverses of each other for every count.
///
/// Everything takes `UnsignedInteger`. A shift or a scan of a signed value is either meaningless or
/// implementation-defined, so the signed types are refused rather than handled.
///
/// @unc A scan stops at the type's width, and that width is the
/// compiler's: `UnsignedInteger` admits only the built-in integer types, so a
/// 128-bit integer has no scan here, and a caller who wants the count as
/// `usize` widens it themselves. `probe_bit_width` and its `check-hotpath` budget
/// cover `bit_width` in `align.hpp`; the scans, the count and the rotates here
/// have no probe, so "a single instruction" there is the backend's behaviour
/// rather than a number a gate recorded. And a
/// rotate count the caller meant as a rejected precondition -- `rotl<u8>(x, 9)`
/// -- rotates by one instead of failing, because the modulo is a defined answer
/// and not a check.

#include <dreadstd/core/nums.hpp>

namespace dreadstd::core
{
/// @param value the word to count
/// @return how many bits of `value` are set
/// @note One compiler builtin over `T`'s own width, so the count cannot include bits above the
/// type's width and no masking is needed first.
template<UnsignedInteger T> [[nodiscard]] constexpr auto popcount(T value) noexcept -> T
{
    return static_cast<T>(__builtin_popcountg(value));
}

/// @param value the word to scan
/// @return the number of leading zero bits, or the width of `T` when `value` is 0
/// @note The zero case is branched around the builtin rather than passed to it: the builtin's
/// answer for zero is a compiler extension that a constant expression cannot read, and the width is
/// the answer this header documents.
template<UnsignedInteger T> [[nodiscard]] constexpr auto clz(T value) noexcept -> T
{
    constexpr T WIDTH = static_cast<T>(sizeof(T) * 8);
    return value == T{} ? WIDTH : static_cast<T>(__builtin_clzg(value));
}

/// @param value the word to scan
/// @return the number of trailing zero bits, or the width of `T` when `value` is 0
/// @note The zero case is branched around the builtin for the same reason as `clz`.
template<UnsignedInteger T> [[nodiscard]] constexpr auto ctz(T value) noexcept -> T
{
    constexpr T WIDTH = static_cast<T>(sizeof(T) * 8);
    return value == T{} ? WIDTH : static_cast<T>(__builtin_ctzg(value));
}

/// Rotates `value` left by `count` bits.
///
/// @param value the word to rotate
/// @param count the distance, of the same type as `value`; taken modulo the width
/// @return `value` with its bits moved towards the most significant end, wrapping into the low end
/// @note A count of `0` and a count equal to the width both return `value`, and a larger count
/// rotates by its remainder. The zero case returns early because the complementary shift would
/// otherwise be by the full width, which is undefined for a 32- or 64-bit word.
template<UnsignedInteger T> [[nodiscard]] constexpr auto rotl(T value, T count) noexcept -> T
{
    constexpr T WIDTH = static_cast<T>(sizeof(T) * 8);
    T const shift     = static_cast<T>(count % WIDTH);
    if (shift == T{})
    {
        return value;
    }
    return static_cast<T>(static_cast<T>(value << shift) |
                          static_cast<T>(value >> static_cast<T>(WIDTH - shift)));
}

/// Rotates `value` right by `count` bits.
///
/// @param value the word to rotate
/// @param count the distance, of the same type as `value`; taken modulo the width
/// @return `value` with its bits moved towards the least significant end, wrapping into the high
/// end
/// @note `rotr(rotl(value, count), count) == value` for every count, which is what makes the modulo
/// the right definition of an out-of-range count.
template<UnsignedInteger T> [[nodiscard]] constexpr auto rotr(T value, T count) noexcept -> T
{
    constexpr T WIDTH = static_cast<T>(sizeof(T) * 8);
    T const shift     = static_cast<T>(count % WIDTH);
    if (shift == T{})
    {
        return value;
    }
    return static_cast<T>(static_cast<T>(value >> shift) |
                          static_cast<T>(value << static_cast<T>(WIDTH - shift)));
}
}  // namespace dreadstd::core
