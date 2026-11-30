/// @file smoke.cpp
/// @brief Smallest end-to-end use of the library: one owned resource, released
/// exactly once, no hosted runtime underneath.
///
/// This file is also load-bearing for tooling: CMake emits
/// `compile_commands.json` per target, so a header-only project needs at least
/// one real translation unit here or clangd and clang-tidy have no flags to
/// read (`just cc` symlinks it to the repo root).

#include <dreadstd/core/handle.hpp>
#include <dreadstd/core/array.hpp>

namespace
{
struct Frame
{
    unsigned len;
};

void release(Frame* f) noexcept
{
    f->len = 0;
}
}  // namespace

/// Own a frame for the duration of the scope and let the destructor release it.
///
/// @return 0 when the Handle owns the frame at the expected length
/// @return 1 when acquisition or the length check failed
auto main() -> int
{
    using dreadstd::core::Handle;

    Frame buffer{.len = 64};
    auto owned{Handle<Frame, release>::acquire(&buffer)};

    // The destructor releases it, so there is no close() on the success path.
    return (owned && owned->len == 64) ? 0 : 1;
}
