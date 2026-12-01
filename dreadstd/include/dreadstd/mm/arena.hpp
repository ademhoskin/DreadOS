#pragma once

/// @file arena.hpp
/// @brief A bump allocator over storage the caller owns: allocate forward,
/// never free, reset all at once.
///
/// An `Arena` holds a `Span<u8>` and a cursor. `alloc(size, align)` rounds the
/// cursor up to `align`, hands out the bytes it skipped and advances past them;
/// `reset` sets the cursor to zero, the only deallocation. Nothing here
/// allocates, frees, constructs or zeros: `alloc` returns bytes, not an object,
/// the storage is the caller's argument, and placing an object in the returned
/// bytes is the caller's step.
///
/// `align` must be a nonzero power of two, or `alloc` returns
/// `ArenaError::InvalidAlignment`. The alignment is the offset's, so the
/// returned address is aligned only when the span's first byte is: declare the
/// storage `alignas(N)`. The padding a request spends is gone for good. A
/// zero-size request returns the empty span and leaves the cursor where it is,
/// though an invalid `align` is still refused. The cursor is a plain `usize`,
/// so one arena is single-threaded: one per core or an external lock.
///
/// @unc `reset()` invalidates every span the arena handed out
/// and nothing sees a stale one: writing through a span after the reset
/// corrupts whatever was allocated next, and writing through it after the arena
/// itself is gone is a use-after-scope no mechanism here detects. Nothing
/// records which spans are live, so the same bytes can be handed out twice by
/// resetting and reallocating, and two arenas -- or two copies of one arena,
/// since copying copies a cursor -- over the same storage hand out the same
/// bytes with no error. Nor is the size of an allocation remembered: an
/// `alloc(4, 4)` span is a `Span<u8>` like any other and nothing stops a write
/// past its fourth byte. Nothing checks that the storage is aligned to the
/// alignments asked of it either: a span whose first byte is at an odd address
/// hands out spans whose offsets are aligned and whose addresses are not, and
/// every alignment claim then holds relative to the base and fails in absolute
/// terms. And the alignment is checked for the shape of its value, not against
/// the storage: an `align` larger than the capacity is not an error, it simply
/// cannot be satisfied once the cursor leaves zero, so it reports `Exhausted`
/// on the first allocation that no longer fits rather than up front.

#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::mm
{
using dreadstd::core::Result;
using dreadstd::core::Span;
using dreadstd::core::u8;
using dreadstd::core::usize;
using dreadstd::core::Unit;
/// Why `Arena::alloc` returned nothing.
enum class ArenaError : u8
{
    Exhausted,  ///< the request, padding included, does not fit in what is left
    InvalidAlignment,  ///< the requested alignment is zero or not a power of
                       ///< two
};

/// A bump allocator over a caller-supplied byte range.
///
/// Construct one over storage the caller keeps alive (a stack array, a static
/// buffer, a page the kernel handed over), take bytes with `alloc`, and give
/// them all back with `reset`. With no per-allocation free an arena cannot
/// fragment or leak a single allocation, but a caller that needs to release one
/// object early needs a `Pool` instead.
///
/// @note Three words: the storage view and the cursor, so `sizeof(Arena) ==
/// sizeof(Span<u8>) + sizeof(usize)`. A copy is an independent cursor over the
/// same bytes, not a shared arena.
class Arena
{
public:
    /// Views `storage` as the arena's whole capacity.
    ///
    /// @param storage the bytes to hand out; the arena keeps the view, not the
    /// memory
    /// @post `used() == 0`, `capacity() == storage.size()`, `remaining() ==
    /// capacity()`
    constexpr explicit Arena(Span<u8> storage) noexcept : m_storage{storage}
    {
    }

    /// Reserves `size` bytes, the first of them at the next multiple of
    /// `align`.
    ///
    /// @param size the number of bytes wanted; zero reserves nothing
    /// @param align the alignment of the first byte, a nonzero power of two
    /// @return the reserved bytes, or why none were reserved
    /// @post on success the cursor is past the returned bytes and `used()` has
    /// grown by `size` plus any padding; on failure nothing changed, so a
    /// caller that handles the error does not need to `reset`
    /// @note Padding is spent from the cursor and never reclaimed, and the
    /// returned offset is a multiple of `align`, so declare the storage
    /// `alignas(align)` for the address to be aligned too. A zero `size`
    /// returns the empty span and leaves the cursor in place, but `align` is
    /// checked first, so a zero-size request with an invalid alignment is still
    /// `InvalidAlignment`. `align` is checked, not masked: rounding with a
    /// non-power-of-two would produce a span aligned to nothing.
    [[nodiscard]] constexpr auto alloc(usize size, usize align) noexcept
        -> Result<Span<u8>, ArenaError>
    {
        if (align == 0 || (align & (align - 1)) != 0)
        {
            return Result<Span<u8>, ArenaError>::err(
                ArenaError::InvalidAlignment);
        }
        if (size == 0)
        {
            return Result<Span<u8>, ArenaError>::ok(Span<u8>{});
        }
        usize const mask{align - 1};
        usize const padding{(align - (m_used & mask)) & mask};
        usize const left{m_storage.size() - m_used};
        if (padding > left || size > left - padding)
        {
            return Result<Span<u8>, ArenaError>::err(ArenaError::Exhausted);
        }
        u8* const start{&m_storage[m_used + padding]};
        m_used += padding + size;
        return Result<Span<u8>, ArenaError>::ok(Span<u8>(start, size));
    }

    /// Discards every allocation at once.
    ///
    /// @post `used() == 0` and `remaining() == capacity()`
    /// @warning Every span this arena handed out now overlaps whatever is
    /// allocated next, so using one afterwards is a bug nothing detects.
    constexpr auto reset() noexcept -> Unit
    {
        m_used = 0;
        return Unit{};
    }

    /// @return how many bytes have been handed out, padding included
    [[nodiscard]] constexpr auto used() const noexcept -> usize
    {
        return m_used;
    }

    /// @return how many bytes are left, which is what the next `alloc` may
    /// spend
    [[nodiscard]] constexpr auto remaining() const noexcept -> usize
    {
        return m_storage.size() - m_used;
    }

    /// @return the size of the storage the arena was built over
    [[nodiscard]] constexpr auto capacity() const noexcept -> usize
    {
        return m_storage.size();
    }

private:
    Span<u8> m_storage;  ///< the bytes to hand out; the arena neither owns nor
                         ///< extends it
    usize m_used{0};     ///< how far the cursor has moved, padding included
};
}  // namespace dreadstd::mm
