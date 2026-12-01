#pragma once

/// @file narrow.hpp
/// @brief Checked and unchecked conversions between integer widths.
///
/// `narrow<T>` returns the value or `NarrowError::OutOfRange`; `narrow_cast<T>`
/// is `static_cast` whose name says so. C++ spells value-preserving and
/// value-destroying conversions alike, and in a kernel the second is how a
/// length becomes a buffer overrun. Both take `Integer`, so `bool` and
/// character types are refused: a character is a code unit, its width a
/// question of encoding.
///
/// @unc No conversion is bound to a destination width by the type:
/// `narrow<u8>(x)` returns a `Result<u8, NarrowError>`, so forgetting
/// `has_value()` is caught by `[[nodiscard]]`, but `narrow_cast<u8>` is a
/// `static_cast` with a longer name and truncates silently, which is its
/// purpose, and nothing checks that the caller's range proof was real. Neither
/// form accepts an enum or a pointer: widths only, and reaching a pointer
/// through an integer is `bit_cast`'s job.

#include <dreadstd/core/detail/limits.hpp>
#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
using dreadstd::core::detail::is_same_v;
using dreadstd::core::detail::is_unsigned_v;
using dreadstd::core::detail::max_value;
using dreadstd::core::detail::min_value;
/// Why a narrowing conversion failed.
enum class NarrowError : u8
{
    OutOfRange,  ///< the value is not representable in the destination type
};

/// Converts `value` to `To` when the value survives the conversion.
///
/// @tparam To the destination integer type
/// @tparam From the source integer type, deduced
/// @param value the value to convert
/// @return the converted value, or `NarrowError::OutOfRange` when `value` is
/// not representable in `To`
/// @note Every comparison is made in a 64-bit type wide enough for both
/// operands, so no intermediate conversion can wrap and turn a failure into a
/// success.
template<Integer To, Integer From>
[[nodiscard]] constexpr auto narrow(From value) noexcept
    -> Result<To, NarrowError>
{
    if constexpr (is_same_v<To, From>)
    {
        return Result<To, NarrowError>::ok(static_cast<To>(value));
    }
    else if constexpr (is_unsigned_v<To>)
    {
        if constexpr (!is_unsigned_v<From>)
        {
            if (value < From{})
            {
                return Result<To, NarrowError>::err(NarrowError::OutOfRange);
            }
        }
        if (static_cast<u64>(value) > static_cast<u64>(detail::max_value<To>()))
        {
            return Result<To, NarrowError>::err(NarrowError::OutOfRange);
        }
        return Result<To, NarrowError>::ok(static_cast<To>(value));
    }
    else
    {
        if constexpr (is_unsigned_v<From>)
        {
            if (static_cast<u64>(value) >
                static_cast<u64>(detail::max_value<To>()))
            {
                return Result<To, NarrowError>::err(NarrowError::OutOfRange);
            }
        }
        else
        {
            if (static_cast<i64>(value) <
                    static_cast<i64>(detail::min_value<To>()) ||
                static_cast<i64>(value) >
                    static_cast<i64>(detail::max_value<To>()))
            {
                return Result<To, NarrowError>::err(NarrowError::OutOfRange);
            }
        }
        return Result<To, NarrowError>::ok(static_cast<To>(value));
    }
}

/// Converts `value` to `To` with `static_cast` semantics.
///
/// @tparam To the destination integer type
/// @tparam From the source integer type, deduced
/// @param value the value to convert
/// @return the converted value, truncated modulo `2^width(To)` when it does not
/// fit, and adjusted by the sign representation when either type is signed
/// @warning Not value-preserving. Reach past it only when the range has already
/// been proven, and prefer `narrow` where that proof is not written down.
template<Integer To, Integer From>
[[nodiscard]] constexpr auto narrow_cast(From value) noexcept -> To
{
    return static_cast<To>(value);
}
}  // namespace dreadstd::core
