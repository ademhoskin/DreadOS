#pragma once

/// @file limits.hpp
/// @brief The largest and smallest value of an integer type, without `<limits>`.
///
/// `numeric_limits` is a standard header, and this library does not include
/// standard headers. The two functions here are the part of it that the
/// arithmetic headers actually need; a full `limits<T>` with digits, radix and
/// the rest arrives with the header that first wants it.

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
        // 2^(bits-1) - 1 computed in u64: for every signed type at most 64 bits
        // wide, that is exactly the maximum, and no intermediate overflows.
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
        // -max - 1 is the minimum in two's complement, and the subtraction is
        // exact here because max is not the most negative value.
        return static_cast<T>(-static_cast<T>(max_value<T>()) - 1);
    }
}
}  // namespace dreadstd::core::detail
