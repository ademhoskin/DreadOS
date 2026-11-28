#pragma once

/// @file arena.hpp
/// @brief A bump allocator over storage the caller owns: allocate forward, never free, reset all
/// at once.
///
/// An `Arena` holds a `Span<u8>` the caller handed it and a cursor into it. `alloc` moves the
/// cursor forward and returns the bytes it skipped; `reset` puts the cursor back at zero, which is
/// the only deallocation there is. Nothing here allocates, frees, constructs or zeros: the storage
/// is an argument, its lifetime is the caller's, and constructing an object in the bytes it hands
/// out needs placement new, which in a constant expression is `std::construct_at` in a standard
/// header this library must not depend on.
///
/// **`alloc` returns bytes, not an object.** Constructing into the returned span is the caller's
/// step, which is why the return type is `Span<u8>` and why the header states nothing about
/// lifetimes past the bytes themselves.
///
/// **Alignment is honoured, by spending bytes.** `alloc(size, align)` starts at the next multiple
/// of `align` above the cursor and the padding between the old cursor and that multiple is gone for
/// good: it is never reclaimed, not even by a later `reset` (which reclaims everything). An `align`
/// that is zero or not a power of two is refused with `ArenaError::InvalidAlignment` instead of
/// being masked, because rounding a cursor with a non-power-of-two mask returns bytes that are not
/// aligned to anything, silently.
///
/// **The alignment is the offset's, so the storage has to be aligned.** The cursor is an offset
/// into the span and is rounded as an offset: a request for `align` bytes lands on an offset that
/// is a multiple of `align`, which is an address that is a multiple of `align` only if the span's
/// first byte is. Declare the buffer `alignas(...)` at the strictest alignment the caller asks for
/// -- the arena cannot, because reading the base's address as an integer needs the one cast
/// `byte_cast.hpp` owns.
///
/// **A zero-size request takes nothing.** `alloc(0, align)` returns the empty span and does not
/// move the cursor, however little is left: no bytes are handed out, so there is no address for the
/// alignment to apply to, and a request that reserves nothing has no reason to be able to report
/// `Exhausted`. An invalid `align` is still refused, because that check is about the argument and
/// not about the request: a caller that passes `3` has the same bug at size zero.
///
/// **One writer.** The cursor is a plain `usize` and no operation here is atomic, so an arena is
/// single-threaded by construction: one arena per core, or an external lock.
///
/// @unc `reset()` invalidates every span the arena handed out
/// and nothing sees a stale one: writing through a span after the reset corrupts whatever was
/// allocated next, and writing through it after the arena itself is gone is a use-after-scope no
/// mechanism here detects. Nothing records which spans are live, so the same bytes can be handed
/// out twice by resetting and reallocating, and two arenas -- or two copies of one arena, since
/// copying copies a cursor -- over the same storage hand out the same bytes with no error. Nor is
/// the size of an allocation remembered: an `alloc(4, 4)` span is a `Span<u8>` like any other and
/// nothing stops a write past its fourth byte. Nothing checks that the storage is aligned to the
/// alignments asked of it either: a span whose first byte is at an odd address hands out spans
/// whose offsets are aligned and whose addresses are not, and every alignment claim then holds
/// relative to the base and fails in absolute terms. And the alignment is checked for the shape of
/// its value, not against the storage: an `align` larger than the capacity is not an error, it
/// simply cannot be satisfied once the cursor leaves zero, so it reports `Exhausted` on the first
/// allocation that no longer fits rather than up front.

#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::mm
{
using dreadstd::core::Result;
using dreadstd::core::Span;
using dreadstd::core::u8;
using dreadstd::core::usize;
/// Why `Arena::alloc` returned nothing.
enum class ArenaError : u8
{
    Exhausted,        ///< the request, padding included, does not fit in what is left
    InvalidAlignment  ///< the requested alignment is zero or not a power of two
};

/// A bump allocator over a caller-supplied byte range.
///
/// Construct one over storage the caller keeps alive -- a stack array, a static buffer, a page the
/// kernel handed over -- then take bytes from it with `alloc` and give them all back at once with
/// `reset`. There is no per-allocation free, which is the trade: an arena cannot fragment and
/// cannot leak a single allocation, and a caller that needs to release one object early needs a
/// `Pool` instead.
///
/// @note Three words: the storage view and the cursor, so
/// `sizeof(Arena) == sizeof(Span<u8>) + sizeof(usize)`. A copy is an independent cursor over the
/// same bytes, not a shared arena.
class Arena
{
public:
    /// Views `storage` as the arena's whole capacity.
    ///
    /// @param storage the bytes to hand out; the arena keeps the view, not the memory
    /// @post `used() == 0`, `capacity() == storage.size()`, `remaining() == capacity()`
    constexpr explicit Arena(Span<u8> storage) noexcept : m_storage(storage)
    {
    }

    /// Reserves `size` bytes, the first of them at the next multiple of `align`.
    ///
    /// @param size the number of bytes wanted; zero reserves nothing
    /// @param align the alignment of the first byte, a nonzero power of two
    /// @return the reserved bytes, or why none were reserved
    /// @post on success the cursor is past the returned bytes and `used()` has grown by `size` plus
    /// any padding; on failure nothing changed, so a caller that handles the error does not need to
    /// `reset`
    /// @note The padding before the first byte is spent, not reclaimed, and it is padding from the
    /// cursor, so the result is a multiple of `align` bytes into the storage -- declare the storage
    /// `alignas(align)` or larger for the address to be aligned as well. A zero `size` returns the
    /// empty span (a null pointer with zero length) and leaves the cursor where it was: nothing was
    /// handed out, so there is no address to align and nothing to run out of. `align` is checked
    /// before `size`, so a zero-size request with an invalid alignment is still
    /// `InvalidAlignment`.
    /// @note `align` is checked rather than trusted: `0`, `3`, `6` and every other non-power-of-two
    /// are refused with `ArenaError::InvalidAlignment`, because the masking that rounds a cursor
    /// would otherwise produce a span that is not aligned to anything and say nothing.
    [[nodiscard]] constexpr auto alloc(usize size, usize align) noexcept
        -> Result<Span<u8>, ArenaError>
    {
        if (align == 0 || (align & (align - 1)) != 0)
        {
            return Result<Span<u8>, ArenaError>::err(ArenaError::InvalidAlignment);
        }
        if (size == 0)
        {
            return Result<Span<u8>, ArenaError>::ok(Span<u8>{});
        }
        usize const mask    = align - 1;
        usize const padding = (align - (m_used & mask)) & mask;
        usize const left    = m_storage.size() - m_used;
        if (padding > left || size > left - padding)
        {
            return Result<Span<u8>, ArenaError>::err(ArenaError::Exhausted);
        }
        u8* const start  = &m_storage[m_used + padding];
        m_used          += padding + size;
        return Result<Span<u8>, ArenaError>::ok(Span<u8>(start, size));
    }

    /// Discards every allocation at once.
    ///
    /// @post `used() == 0` and `remaining() == capacity()`
    /// @warning Every span this arena handed out now overlaps whatever is allocated next, so using
    /// one afterwards is a bug nothing detects.
    constexpr auto reset() noexcept -> void
    {
        m_used = 0;
    }

    /// @return how many bytes have been handed out, padding included
    [[nodiscard]] constexpr auto used() const noexcept -> usize
    {
        return m_used;
    }

    /// @return how many bytes are left, which is what the next `alloc` may spend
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
    Span<u8> m_storage;  ///< the bytes to hand out; the arena neither owns nor extends it
    usize m_used = 0;    ///< how far the cursor has moved, padding included
};
}  // namespace dreadstd::mm
