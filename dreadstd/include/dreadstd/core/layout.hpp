#pragma once

/// @file layout.hpp
/// @brief Cache-line alignment and padding for per-core data.
///
/// `CacheLine<T>` gives `T` the cache-line size as its alignment, removing
/// false sharing for compiler-placed objects. `Padded<T>` gives a value a whole
/// line of storage while leaving its alignment alone, the shape a per-core
/// array wants because the array's base, not each element, decides the address.
///
/// **`CACHE_LINE` is 64**, the x86-64 line size. A target with a different
/// line, many aarch64 parts or x86 ones whose adjacent-line prefetcher bounces
/// a 64-byte pair, needs the constant changed; the wrappers and every
/// `static_assert` in `tests/layout.cpp` follow it. `CPUID` is a runtime
/// instruction, so the number is a stated compile-time assumption, not a
/// measurement.
///
/// @unc A wrong `CACHE_LINE` for the target is not detected: it compiles, the
/// alignment still holds, and the only symptom is the false sharing the type
/// existed to prevent, which shows up as a number and never as a failure.
/// `CacheLine<T>` and `Padded<T>` order bytes; neither makes a concurrent
/// access safe, so an unsynchronised write is still a data race whatever line
/// it lands on. `Padded<T>` cannot align an array's base, deliberately:
/// changing `alignof` would change what the element demands of a caller that
/// may not be able to supply it, so a `Padded<T>` array is line-separated only
/// when its own address is line-aligned, and a `Padded<T>` outside an array
/// does not move at all.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
/// The cache-line size in bytes assumed by `CacheLine<T>` and `Padded<T>`.
///
/// @note 64 is the x86-64 line size; change it for another target. Nothing
/// detects the mismatch, and a wrong value costs the false sharing these
/// wrappers exist to remove, not a visible failure.
inline constexpr usize CACHE_LINE{64};

namespace detail
{
/// Storage that contributes exactly `N` bytes and no alignment.
///
/// @tparam N the number of reserved bytes
/// @note The `N == 0` specialization is empty, so it costs nothing under
/// `[[no_unique_address]]`; a `char[0]` member would be a GNU extension and
/// `check-floor` uses `-pedantic-errors`.
template<usize N> struct LinePadding
{
    Array<char, N> bytes;  ///< reserved storage; never read or written
};

/// The zero-byte case: an empty type, so `Padded<T>` for a whole-line `T` adds
/// nothing.
template<> struct LinePadding<0>
{
};
}  // namespace detail

/// @tparam T the value type
///
/// `T` with the cache-line size as its alignment: `sizeof` is `sizeof(T)`
/// rounded up to whole lines, and every object starts on a line boundary, so
/// two consecutive elements can never share a line.
template<typename T> struct alignas(CACHE_LINE) CacheLine
{
    T value;  ///< the stored value
};

/// @tparam T the value type
///
/// `T` with `sizeof` rounded up to whole lines and `alignof` left unchanged.
/// Consecutive elements are one line apart in address; whether each lands on a
/// line boundary is the array's own alignment, which this type does not change.
template<typename T> struct Padded
{
    T value;  ///< the stored value

    /// Reserved bytes that round the object up to a whole number of lines.
    ///
    /// @note Implementation detail forced into the public interface by the
    /// aggregate shape: never read or written. Its size is zero when `T` is
    /// already a whole number of lines.
    [[no_unique_address]]
    detail::LinePadding<(CACHE_LINE - (sizeof(T) % CACHE_LINE)) % CACHE_LINE>
        padding{};
};
}  // namespace dreadstd::core
