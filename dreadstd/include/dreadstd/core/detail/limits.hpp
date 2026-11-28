#pragma once

/// @file limits.hpp
/// @brief The largest and smallest value of an integer type, without `<limits>`.
///
/// `max_value` and `min_value` are the part of `numeric_limits` the arithmetic
/// headers need, written without a standard header.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core::detail
{
/// @tparam T an integer type
/// @return the largest value representable in `T`
template<Integer T> [[nodiscard]] constexpr auto max_value() noexcept -> T
{
    if constexpr (is_unsigned_v<T>)
    {
        return static_cast<T>(~T{});
    }
    else
    {
        // Every signed type here is at most 64 bits, so the u64 shift is exact.
        return static_cast<T>((static_cast<u64>(1) << (sizeof(T) * 8 - 1)) - 1);
    }
}

/// @tparam T an integer type
/// @return the smallest value representable in `T`; zero for unsigned types
template<Integer T> [[nodiscard]] constexpr auto min_value() noexcept -> T
{
    if constexpr (is_unsigned_v<T>)
    {
        return T{};
    }
    else
    {
        // In two's complement the minimum is -max - 1, and the subtraction is
        // exact because max is not the most negative value.
        return static_cast<T>(-static_cast<T>(max_value<T>()) - 1);
    }
}
}  // namespace dreadstd::core::detail
