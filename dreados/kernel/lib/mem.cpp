// The freestanding memory primitives the kernel contract defines.

#include <dreadstd/core/widths.hpp>

using dreadstd::core::u8;
using dreadstd::core::usize;

extern "C"
{
    auto memset(void* destination, int value, usize count) noexcept -> void*
    {
        auto* const bytes{static_cast<u8*>(destination)};
        for (usize index{0}; index < count; ++index)
        {
            bytes[index] = static_cast<u8>(value);
        }
        return destination;
    }

    auto memcpy(void* destination, void const* source, usize count) noexcept
        -> void*
    {
        auto* const to{static_cast<u8*>(destination)};
        auto const* const from{static_cast<u8 const*>(source)};
        for (usize index{0}; index < count; ++index)
        {
            to[index] = from[index];
        }
        return destination;
    }

    auto memmove(void* destination, void const* source, usize count) noexcept
        -> void*
    {
        auto* const to{static_cast<u8*>(destination)};
        auto const* const from{static_cast<u8 const*>(source)};
        if (to < from)
        {
            for (usize index{0}; index < count; ++index)
            {
                to[index] = from[index];
            }
        }
        else
        {
            for (usize index{count}; index > 0; --index)
            {
                to[index - 1] = from[index - 1];
            }
        }
        return destination;
    }

    auto memcmp(void const* left, void const* right, usize count) noexcept
        -> int
    {
        auto const* const first{static_cast<u8 const*>(left)};
        auto const* const second{static_cast<u8 const*>(right)};
        for (usize index{0}; index < count; ++index)
        {
            if (first[index] != second[index])
            {
                return static_cast<int>(first[index]) -
                       static_cast<int>(second[index]);
            }
        }
        return 0;
    }
}
