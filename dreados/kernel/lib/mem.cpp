// The freestanding memory primitive the kernel contract defines.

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
}
