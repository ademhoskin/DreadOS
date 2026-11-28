#pragma once

/// @file page_alloc.hpp
/// @brief The LLFREE-lower frame allocator: bitfields, no lock, CAS alloc/free.
///
/// One `ChunkBits` per 2 MiB chunk (eight 64-bit words, a set bit is a free
/// frame), one `ChunkEntry` for its free counter and huge flag, one
/// `RegionEntry` per 1 GiB for its count of fully-free chunks and its Huge1g
/// flag. The invariant the implementation keeps is
/// `free_count == popcount(chunk bits)`, and a chunk whose counter is 512 is,
/// by construction, one contiguous free 2 MiB.
///
/// The allocator satisfies `PageSource` and `LargePageSource`; nothing else is
/// public. The metadata tables are laid out inside a carve-out the boot
/// allocator hands over, so `metadata_for` says how large that carve must be and
/// `tables` says where the three tables sit in it.
///
/// @unc Double free, a forged (address, count) pair, and a free of a run that
/// was never handed out are unrepresentable in the concepts; the implementation
/// traps on the ones it can cheaply recognise and the host suite checks the rest
/// with a bitmap oracle. Nothing checks that a caller's node argument is the
/// node the hardware has.

#include "dreadstd/core/array.hpp"
#include "dreadstd/core/span.hpp"
#include "dreadstd/core/unit.hpp"
#include "dreadstd/core/widths.hpp"
#include "dreadstd/mm/addr.hpp"
#include "dreadstd/mm/large_pages.hpp"
#include "dreadstd/mm/pages.hpp"
#include "dreadstd/sync/atomic.hpp"

namespace dreados::mm
{
/// 512-bit allocation map for one 2 MiB chunk: 8 words, 64 frames each.
///
/// A set bit is a free frame. Naturally aligned, as `AtomicValue` requires.
struct ChunkBits
{
    dreadstd::core::Array<dreadstd::sync::Atomic<dreadstd::core::u64>, 8>
        m_word; ///< word `w` holds frames `w * 64` through `w * 64 + 63`
};

/// Per-chunk state: the free counter and the huge flag.
struct ChunkEntry
{
    dreadstd::sync::Atomic<dreadstd::core::u16>
        m_free; ///< free frames, 0 (full) to 512 (the whole 2 MiB)
    dreadstd::sync::Atomic<dreadstd::core::u16>
        m_flags; ///< bit 0 set while the chunk is out as one Huge2m page
};

/// Per-1 GiB region state: fully-free chunk count and the Huge1g flag.
///
/// Chunks are indexed absolutely, so a region is 1 GiB aligned and contiguous by
/// construction.
struct RegionEntry
{
    dreadstd::sync::Atomic<dreadstd::core::u16>
        m_full_chunks; ///< chunks with `free == 512`, 0 to 512
    dreadstd::sync::Atomic<dreadstd::core::u16>
        m_flags; ///< bit 0 set while the region is out as one Huge1g page
};

/// One usable span of physical memory. Page-aligned, no holes inside it.
struct UsableRange
{
    dreadstd::mm::PhysAddr start;   ///< first byte of the span
    dreadstd::core::usize bytes{0}; ///< length of the span, page-aligned
};

/// What a carve-out for the metadata needs.
struct Metadata
{
    dreadstd::core::usize bytes{0};      ///< carve size, eight-byte aligned
    dreadstd::core::u64 chunk_count{0};  ///< 2 MiB chunks covered by the map
    dreadstd::core::u64 region_count{0}; ///< 1 GiB regions covered by the map
};

/// Where the three metadata tables live inside a carve.
struct Tables
{
    ChunkBits* bits = nullptr;           ///< `chunk_count` entries
    ChunkEntry* entries = nullptr;       ///< `chunk_count` entries
    RegionEntry* regions = nullptr;      ///< `region_count` entries
    dreadstd::core::u64 chunk_count{0};  ///< chunks the tables cover
    dreadstd::core::u64 region_count{0}; ///< regions the tables cover
};

/// Satisfies `PageSource` and `LargePageSource`; nothing else is public.
class FrameAllocator
{
public:
    /// The carve size and table sizes a map needs.
    ///
    /// @param map the usable spans the allocator will manage
    /// @return the metadata layout; `bytes` is what the boot allocator carves
    /// @pre `map` is sorted by start, so its last span has the highest end
    [[nodiscard]] static auto metadata_for(dreadstd::core::Span<UsableRange const> map) noexcept
        -> Metadata;

    /// Places the metadata tables in a carve.
    ///
    /// @param carve_base the first byte of the carve; eight-byte aligned
    /// @param meta the layout `metadata_for` returned for the same map
    /// @return the three tables and the counts they cover
    [[nodiscard]] static auto tables(void* carve_base, Metadata const& meta) noexcept -> Tables;

    /// Builds the allocator over a memory map.
    ///
    /// @param carve_base the physical start of the metadata carve
    /// @param map the usable spans to manage
    /// @param hhdm_base the virtual address of physical 0, used to zero frames
    /// @return the allocator; its tables sit at `hhdm_base + carve_base`
    /// @pre the carve is at least `metadata_for(map).bytes` bytes and outside every usable span
    [[nodiscard]] static auto init(dreadstd::mm::PhysAddr carve_base,
                                   dreadstd::core::Span<UsableRange const> map,
                                   dreadstd::core::u8* hhdm_base) noexcept -> FrameAllocator;

    ~FrameAllocator() = default;
    FrameAllocator(FrameAllocator const&) = delete;
    auto operator=(FrameAllocator const&) -> FrameAllocator& = delete;
    FrameAllocator(FrameAllocator&&) = delete;
    auto operator=(FrameAllocator&&) -> FrameAllocator& = delete;

    /// PageSource: `count` contiguous, zeroed, 4 KiB frames.
    ///
    /// @param count frames wanted, 1 to 64; above 64 crosses a bitmap word
    /// @return the first frame, or `InvalidCount` / `OutOfMemory`
    [[nodiscard]] auto alloc_pages(dreadstd::core::usize count) noexcept
        -> dreadstd::core::Result<dreadstd::mm::PhysAddr, dreadstd::mm::PageError>;

    /// PageSource: returns a run obtained from `alloc_pages`.
    ///
    /// @param address the first frame of the run
    /// @param count the run's frame count
    /// @return `Unit`; a double free or a bad count traps
    auto free_pages(dreadstd::mm::PhysAddr address, dreadstd::core::usize count) noexcept
        -> dreadstd::core::Unit;

    /// LargePageSource: `count` frames of `size` on `node`.
    ///
    /// @param count frames wanted; a Huge2m or Huge1g request is one page
    /// @param size the page size wanted
    /// @param node the node the run has to be on; v1 has one
    /// @return the first byte, or `OutOfMemory`
    [[nodiscard]] auto alloc_pages(dreadstd::core::usize count,
                                   dreadstd::mm::PageSize size,
                                   dreadstd::mm::NodeId node) noexcept
        -> dreadstd::core::Result<dreadstd::mm::PhysAddr, dreadstd::mm::PageError>;

    /// LargePageSource: returns a run obtained from the sized `alloc_pages`.
    ///
    /// @param address the first byte of the run
    /// @param count the run's page count
    /// @param size the size the run was allocated in
    /// @return `Unit`; a double free or a bad count traps
    auto free_pages(dreadstd::mm::PhysAddr address,
                    dreadstd::core::usize count,
                    dreadstd::mm::PageSize size) noexcept -> dreadstd::core::Unit;

    /// @param address an address this allocator handed out
    /// @return the node it is on; v1 always `{0}`
    [[nodiscard]] auto node_of(dreadstd::mm::PhysAddr address) noexcept -> dreadstd::mm::NodeId;

    /// @param address an address this allocator handed out
    /// @return the page size it was handed out in
    [[nodiscard]] auto page_size_of(dreadstd::mm::PhysAddr address) noexcept
        -> dreadstd::mm::PageSize;

private:
    static constexpr dreadstd::core::u64 K_CHUNK = {2UL * 1024 * 1024};
    static constexpr dreadstd::core::u16 K_FRAMES_PER_CHUNK = 512;
    static constexpr dreadstd::core::u16 K_CHUNKS_PER_REGION = 512;

    FrameAllocator(Tables tables, dreadstd::core::u8* hhdm_base) noexcept;

    ChunkBits* m_bits;
    ChunkEntry* m_entries;
    RegionEntry* m_regions;
    dreadstd::core::u64 m_chunk_count;
    dreadstd::core::u64 m_region_count;
    dreadstd::core::u64 m_hint{0};
    dreadstd::core::u8* m_hhdm_base;
};
} // namespace dreados::mm
