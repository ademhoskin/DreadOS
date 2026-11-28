#pragma once

/// @file mem.hpp
/// @brief Byte copies, fills, comparisons and erasure over `Span` views.
///
/// These are the byte-level operations on the views `byte_cast.hpp` produces: a `Span<u8>` is
/// already the caller's buffer, so nothing here allocates, owns or extends lifetime. `copy` is the
/// non-overlapping byte copy, `fill` writes one value through a view, `compare` orders two views
/// bytewise, and `zero` is `fill` with zero, spelled separately because scrubbing a secret is a
/// distinct intent from filling a buffer with a known byte.
///
/// **The platform may provide the bulk operation.** `copy` and `compare` call the compiler's
/// builtins, which lower to instructions where the size is known and to the platform's `memcpy` and
/// `memcmp` otherwise -- the five symbols the library leaves to the kernel.
/// `fill` and `zero` are byte loops, and the compiler's
/// loop-idiom pass may turn one into a `memset` call for the same reason. None of them is defined
/// here.
///
/// **`copy` copies the smaller of the two lengths** and returns how many bytes it moved. Equal
/// lengths copy the whole source; a short destination copies a prefix; a short source leaves the
/// destination's tail untouched. Nothing traps on a length mismatch, because a byte count is data,
/// not a violated invariant.
///
/// @unc `copy` does not detect overlap: a source and destination
/// that share storage are a precondition violation and the result is whatever
/// `memcpy` makes of it, which can duplicate or lose bytes depending on direction
/// and length. Use a direction-aware move for that case; the library has no
/// `memmove` wrapper. Nothing here validates the bytes: `compare` orders the
/// object representation of whatever was written, so two values of the same type
/// can order differently because of padding, and `copy` of a live object carries
/// that padding with it. `fill` and `zero` write bytes, not values: a caller who
/// zeroes an object with a pointer or a `bool` in it leaves a trap
/// representation, and nothing here knows the type that owns the storage. A
/// zero-length span with a null `data()` is accepted because no byte is touched;
/// whether the pointer is valid for the length is `Span`'s stated
/// invariant and is not re-checked. `zero` is a plain store loop, not a
/// security barrier: the compiler may remove it from storage it proves dead
/// after the last read, so erasing a key needs its own no-elide treatment.

#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::mm
{
using dreadstd::core::Span;
using dreadstd::core::isize;
using dreadstd::core::u8;
using dreadstd::core::usize;
/// Copies bytes from `src` to `dst`, which must not overlap.
///
/// @param dst the destination view
/// @param src the source view
/// @return the number of bytes copied: the smaller of the two lengths
/// @pre `dst` and `src` do not overlap
/// @pre each view's `data()` is valid for its `size()`
/// @note A byte copy, not a value move or a lifetime operation: the bytes land
/// in storage that was already alive.
[[nodiscard]] constexpr auto copy(Span<u8> dst, Span<u8 const> src) noexcept -> usize
{
    usize const count = dst.size() < src.size() ? dst.size() : src.size();
    if (count != 0)
    {
        __builtin_memcpy(dst.data(), src.data(), count);
    }
    return count;
}

/// Writes `value` into every byte of `dst`.
///
/// @param dst the view to fill, unchanged when empty
/// @param value the byte to write
constexpr auto fill(Span<u8> dst, u8 value) noexcept -> void
{
    for (usize index = 0; index < dst.size(); ++index)
    {
        dst[index] = value;
    }
}

/// Orders two byte views lexicographically.
///
/// @param lhs the left view
/// @param rhs the right view
/// @return a negative value when `lhs` sorts before `rhs`, zero when the common
/// prefix and both lengths are equal, a positive value otherwise
/// @note The prefix is ordered bytewise as unsigned values; when one view is a
/// prefix of the other, the shorter sorts first.
[[nodiscard]] constexpr auto compare(Span<u8 const> lhs, Span<u8 const> rhs) noexcept -> isize
{
    usize const count = lhs.size() < rhs.size() ? lhs.size() : rhs.size();
    if (count != 0)
    {
        int const order = __builtin_memcmp(lhs.data(), rhs.data(), count);
        if (order != 0)
        {
            return static_cast<isize>(order);
        }
    }
    if (lhs.size() < rhs.size())
    {
        return -1;
    }
    return lhs.size() > rhs.size() ? 1 : 0;
}

/// Writes zero into every byte of `dst`.
///
/// @param dst the view to erase, unchanged when empty
constexpr auto zero(Span<u8> dst) noexcept -> void
{
    fill(dst, u8{0});
}
}  // namespace dreadstd::mm
