#pragma once

/// @file endian.hpp
/// @brief Byte-order conversion between host values and little- or big-endian
/// storage.
///
/// `to_le`/`from_le` convert between a host value and little-endian storage, `to_be`/`from_be` the
/// same for big-endian. The transform is a byte reversal, its own inverse, so both directions of a
/// pair share a body; the names record the direction meant.
///
/// The host order is read once from `__BYTE_ORDER__` into `detail::IS_LITTLE_ENDIAN`, and each
/// function picks its body with `if constexpr`, so the no-op direction costs nothing and neither
/// leaves a branch.
///
/// @unc A wrong direction, or the same conversion applied
/// twice, still compiles and still returns a value: nothing tracks which order a
/// value is stored in, so mixing host-order and wire-order values of one type
/// produces no diagnostic. These functions convert a value, not a buffer, so an
/// unaligned or byte-packed stream is the caller's job. A width that is not 8,
/// 16, 32 or 64 bits is refused by a `static_assert` rather than silently left
/// as-is.

#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
namespace detail
{
/// Whether the target stores the least-significant byte first.
///
/// Read once from the compiler's `__BYTE_ORDER__`. Every conversion below picks
/// its body from this constant, so the host order is decided at translation time
/// rather than tested per call.
inline constexpr bool IS_LITTLE_ENDIAN = __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__;

/// Reverses the bytes of `value`, independently of the host order.
///
/// @tparam T an unsigned integer of 8, 16, 32 or 64 bits
/// @param value the value to reverse
/// @return the value with its byte order reversed
template<UnsignedInteger T> [[nodiscard]] constexpr auto byteswap(T value) noexcept -> T
{
    static_assert(sizeof(T) == 1 || sizeof(T) == 2 || sizeof(T) == 4 || sizeof(T) == 8,
                  "byteswap is defined for 8-, 16-, 32- and 64-bit integers only");
    if constexpr (sizeof(T) == 1)
    {
        return value;
    }
    else if constexpr (sizeof(T) == 2)
    {
        return static_cast<T>(__builtin_bswap16(static_cast<u16>(value)));
    }
    else if constexpr (sizeof(T) == 4)
    {
        return static_cast<T>(__builtin_bswap32(static_cast<u32>(value)));
    }
    else
    {
        return static_cast<T>(__builtin_bswap64(static_cast<u64>(value)));
    }
}
}  // namespace detail

/// Converts a host value to its little-endian representation.
///
/// @tparam T an unsigned integer of 8, 16, 32 or 64 bits
/// @param value the host-order value
/// @return the value whose in-memory bytes are the little-endian encoding of
/// `value`; `value` itself on a little-endian target
/// @note A byte reversal is its own inverse, so this computes the same value as
/// `from_le`; the name says which direction the caller means.
template<UnsignedInteger T> [[nodiscard]] constexpr auto to_le(T value) noexcept -> T
{
    if constexpr (detail::IS_LITTLE_ENDIAN)
    {
        return value;
    }
    else
    {
        return detail::byteswap(value);
    }
}

/// Converts a little-endian value to the host representation.
///
/// @tparam T an unsigned integer of 8, 16, 32 or 64 bits
/// @param value the little-endian value
/// @return the host-order value encoded by `value`; `value` itself on a
/// little-endian target
/// @note A byte reversal is its own inverse, so this computes the same value as
/// `to_le`; the name says which direction the caller means.
template<UnsignedInteger T> [[nodiscard]] constexpr auto from_le(T value) noexcept -> T
{
    if constexpr (detail::IS_LITTLE_ENDIAN)
    {
        return value;
    }
    else
    {
        return detail::byteswap(value);
    }
}

/// Converts a host value to its big-endian representation.
///
/// @tparam T an unsigned integer of 8, 16, 32 or 64 bits
/// @param value the host-order value
/// @return the value whose in-memory bytes are the big-endian encoding of
/// `value`; `value` itself on a big-endian target
/// @note A byte reversal is its own inverse, so this computes the same value as
/// `from_be`; the name says which direction the caller means.
template<UnsignedInteger T> [[nodiscard]] constexpr auto to_be(T value) noexcept -> T
{
    if constexpr (detail::IS_LITTLE_ENDIAN)
    {
        return detail::byteswap(value);
    }
    else
    {
        return value;
    }
}

/// Converts a big-endian value to the host representation.
///
/// @tparam T an unsigned integer of 8, 16, 32 or 64 bits
/// @param value the big-endian value
/// @return the host-order value encoded by `value`; `value` itself on a
/// big-endian target
/// @note A byte reversal is its own inverse, so this computes the same value as
/// `to_be`; the name says which direction the caller means.
template<UnsignedInteger T> [[nodiscard]] constexpr auto from_be(T value) noexcept -> T
{
    if constexpr (detail::IS_LITTLE_ENDIAN)
    {
        return detail::byteswap(value);
    }
    else
    {
        return value;
    }
}
}  // namespace dreadstd::core
