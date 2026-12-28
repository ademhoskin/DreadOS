#pragma once

#include "dreadstd/core/result.hpp"
#include "dreadstd/core/unit.hpp"
#include "dreadstd/core/widths.hpp"
#include "dreadstd/mm/addr.hpp"
#include "dreadstd/mm/pages.hpp"

namespace dreados::boot::mm
{

/// Boot-only linear page allocator over one usable Limine region.
///
/// Single-threaded by construction: boot runs on one CPU, and the handoff to
/// the runtime `FrameAllocator` (`dreados::mm::FrameAllocator`) ends this
/// object's callability, so there is no lock. The suffix is always one
/// contiguous run, so allocation needs no scan and no metadata beyond the
/// cursor.
///
/// Frames come back zeroed: Limine memory is not guaranteed zeroed, so zeroing
/// is this allocator's job, done through the caller-provided HHDM mapping.
///
/// @unc Nothing validates a returned frame is used, and nothing can: there is
/// no bookkeeping to check against. `free_pages` has no legitimate caller
/// during boot and traps, per the `PageSource` trap obligation -- a no-op free
/// would silently accept forged frees. The carve-out is bytes and the handout
/// is frames, so `take_carve_out` rounds its advance up to a frame boundary to
/// keep the two currencies from straddling.
class BumpAllocator
{
public:
    ~BumpAllocator() = default;
    BumpAllocator(BumpAllocator const&) = delete;
    BumpAllocator(BumpAllocator&&) = delete;
    auto operator=(BumpAllocator const&) -> BumpAllocator& = delete;
    auto operator=(BumpAllocator&&) -> BumpAllocator& = delete;

    /// One usable region and the HHDM base that maps physical 0.
    ///
    /// @param start the region's first byte; the caller picks it from the
    /// Limine
    ///              memory map, this site proves it is page-aligned
    /// @param frames the region's usable frame count; proved nonzero here
    /// @param hhdm_base the virtual address of physical 0, as Limine reports it
    /// @return the allocator over `[start, start + frames * PAGE_SIZE)`
    [[nodiscard]] static auto over(dreadstd::mm::PhysAddr start,
                                   dreadstd::core::usize frames,
                                   dreadstd::core::u8* hhdm_base) noexcept
        -> BumpAllocator;

    /// `count` contiguous, zeroed frames from the cursor.
    [[nodiscard]] auto alloc_pages(dreadstd::core::usize count) noexcept
        -> dreadstd::core::Result<dreadstd::mm::PhysAddr,
                                  dreadstd::mm::PageError>;

    /// No caller has a legitimate free during boot: traps.
    [[nodiscard]] static auto free_pages(dreadstd::mm::PhysAddr address,
                                         dreadstd::core::usize count) noexcept
        -> dreadstd::core::Unit;

    /// The runtime allocator's metadata carve-out, line-aligned, frame-rounded.
    ///
    /// The advance rounds up to a whole frame so the carve-out never straddles
    /// a frame a later `alloc_pages` would hand out.
    [[nodiscard]] auto take_carve_out(dreadstd::core::usize bytes) noexcept
        -> dreadstd::core::Result<dreadstd::mm::PhysAddr,
                                  dreadstd::mm::PageError>;

    /// Frames handed out so far, including the carve-out.
    [[nodiscard]] auto allocated_frames() const noexcept
        -> dreadstd::core::usize;

    /// Frames left in the suffix.
    [[nodiscard]] auto free_frames() const noexcept -> dreadstd::core::usize;

private:
    BumpAllocator(dreadstd::mm::PhysAddr start,
                  dreadstd::core::usize frames,
                  dreadstd::core::u8* hhdm_base) noexcept;

    /// Zeroes `count` frames at `page` through the HHDM mapping.
    auto zero_frames(dreadstd::mm::PhysAddr page,
                     dreadstd::core::usize count) noexcept
        -> dreadstd::core::Unit;

    dreadstd::mm::PhysAddr m_start;
    dreadstd::mm::PhysAddr m_end;
    dreadstd::mm::PhysAddr m_cursor;
    dreadstd::core::u8* m_hhdm_base;
};
} // namespace dreados::boot::mm
