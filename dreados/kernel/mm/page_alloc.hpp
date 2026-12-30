#pragma once

/// @file page_alloc.hpp
/// @brief The LLFREE-lower frame allocator: bitfields, no lock, CAS alloc/free.
///
/// One `ChunkBits` per 2 MiB chunk (eight 64-bit words, a set bit is a free
/// frame), one `ChunkEntry` word in its own cache line for its free counter
/// and huge flag, one `RegionEntry` word in its own cache line per 1 GiB for
/// its count of fully-free chunks and its Huge1g flag. Every state transition
/// is one CAS on the entry word, and a reader that decides "allocatable" or
/// "huge" CASes the same word it read.
///
/// The invariant the implementation keeps is `free_count == popcount(chunk
/// bits)` for every chunk that is not out as a huge page; a chunk whose counter
/// is 512 is, by construction, one contiguous free 2 MiB. While a chunk or
/// region is out as a huge page its counter is 0 and its bitmap is not
/// maintained: the whole span belongs to the huge page's owner, so the 512 set
/// bits describe frames the allocator does not hand out from the bitmap.
///
/// The allocator satisfies `PageSource` and `LargePageSource`; beyond those
/// concepts its public surface is default construction, `attach` for
/// in-place initialization of a long-lived allocator, and the static
/// metadata helpers. The metadata tables are laid out inside a carve-out the
/// boot allocator hands over, so `metadata_for` says how large that carve
/// must be and `tables` says where the three tables sit in it. The carve base
/// and `metadata_for(map).bytes` are both cache-line aligned, so every
/// one-cache-line `ChunkBits`, `ChunkEntry` and `RegionEntry` is aligned.
///
/// @unc Double free, a forged (address, count) pair, and a free of a run that
/// was never handed out are unrepresentable in the concepts; the implementation
/// traps on the ones it can cheaply recognise and the host suite checks the
/// rest with a bitmap oracle. Nothing checks that a caller's node argument is
/// the node the hardware has.

#include "dreadstd/core/array.hpp"
#include "dreadstd/core/layout.hpp"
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
/// One cache line (64 bytes): two chunks' bitmaps never share a line, so a
/// set or clear in one chunk does not false-share with another.
struct alignas(dreadstd::core::CACHE_LINE) ChunkBits
{
    dreadstd::core::Array<dreadstd::sync::Atomic<dreadstd::core::u64>, 8>
        m_word; ///< word `w` holds frames `w * 64` through `w * 64 + 63`
};

/// Per-chunk state in one word: the free counter and the huge flag.
///
/// Bits 0 through 9 hold the free frame count, 0 to 512; bit 10 is set while
/// the chunk is out as one Huge2m page. Count 512 and the flag are mutually
/// exclusive by construction: claiming the chunk swaps 512 for the flag in one
/// CAS, and a free that would push the count past 512 traps in the bitmap
/// first. Ten bits are needed because 512 does not fit in nine. One cache line
/// (64 bytes): state updates in one chunk never false-share with another.
struct alignas(dreadstd::core::CACHE_LINE) ChunkEntry
{
    dreadstd::sync::Atomic<dreadstd::core::u32>
        m_state; ///< bits 0..9 free frames, bit 10 Huge2m, bits 11..31 zero
};

/// Per-1 GiB region state in one word: fully-free chunk count and huge flag.
///
/// Bits 0 through 9 hold the number of chunks with `free == 512`, 0 to 512;
/// bit 10 is set while the region is out as one Huge1g page. Same layout and
/// same one-CAS transitions as `ChunkEntry`, one level up, in its own cache
/// line (64 bytes) so state updates in one region never false-share with
/// another.
///
/// Chunks are indexed absolutely, so a region is 1 GiB aligned and contiguous
/// by construction.
struct alignas(dreadstd::core::CACHE_LINE) RegionEntry
{
    dreadstd::sync::Atomic<dreadstd::core::u32>
        m_state; ///< bits 0..9 fully-free chunks, bit 10 Huge1g, bits 11..31
                 ///< zero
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
    dreadstd::core::usize bytes{0};     ///< carve size, cache-line aligned; the
                                        ///< virtual table base is too
    dreadstd::core::u64 chunk_count{0}; ///< 2 MiB chunks covered by the map
    dreadstd::core::u64 region_count{0}; ///< 1 GiB regions covered by the map
};

/// Where the three metadata tables live inside a carve.
struct Tables
{
    ChunkBits* bits{nullptr};            ///< `chunk_count` entries
    ChunkEntry* entries{nullptr};        ///< `chunk_count` entries
    RegionEntry* regions{nullptr};       ///< `region_count` entries
    dreadstd::core::u64 chunk_count{0};  ///< chunks the tables cover
    dreadstd::core::u64 region_count{0}; ///< regions the tables cover
};

/// Satisfies `PageSource` and `LargePageSource`, and exposes default
/// construction, `attach` and the static metadata helpers.
class FrameAllocator
{
public:
    /// A default-constructed allocator with no tables; only a placeholder.
    constexpr FrameAllocator() noexcept = default;

    /// Builds the allocator's tables in a carve and attaches them to this
    /// instance.
    ///
    /// @param carve_base the physical start of the metadata carve
    /// @param map the usable spans to manage
    /// @param hhdm_base the virtual address of physical 0, used to zero frames
    /// @return `Unit`
    /// @pre this allocator is default-constructed or not in use
    /// @pre the carve is at least `metadata_for(map).bytes` bytes and outside
    /// every usable span
    /// @pre the metadata table base, `hhdm_base + carve_base`, is cache-line
    /// aligned (equivalently both `hhdm_base` and `carve_base` are)
    /// @post the allocator behaves as one `init` returned for the same map
    auto attach(dreadstd::mm::PhysAddr carve_base,
                dreadstd::core::Span<UsableRange const> map,
                dreadstd::core::u8* hhdm_base) noexcept -> dreadstd::core::Unit;

    /// The carve size and table sizes a map needs.
    ///
    /// @param map the usable spans the allocator will manage
    /// @return the metadata layout; `bytes` is what the boot allocator carves
    /// @pre `map` is sorted by start, so its last span has the highest end
    [[nodiscard]] static auto
    metadata_for(dreadstd::core::Span<UsableRange const> map) noexcept
        -> Metadata;

    /// Places the metadata tables in a carve.
    ///
    /// @param carve_base the first byte of the carve, the virtual metadata
    /// table base; cache-line aligned so every `ChunkBits` entry is one aligned
    /// cache line
    /// @param meta the layout `metadata_for` returned for the same map
    /// @return the three tables and the counts they cover
    [[nodiscard]] static auto tables(void* carve_base,
                                     Metadata const& meta) noexcept -> Tables;

    /// Builds the allocator over a memory map.
    ///
    /// @param carve_base the physical start of the metadata carve
    /// @param map the usable spans to manage
    /// @param hhdm_base the virtual address of physical 0, used to zero frames
    /// @return the allocator; its tables sit at `hhdm_base + carve_base`
    /// @pre the carve is at least `metadata_for(map).bytes` bytes and outside
    /// every usable span
    /// @pre the metadata table base, `hhdm_base + carve_base`, is cache-line
    /// aligned (equivalently both `hhdm_base` and `carve_base` are)
    [[nodiscard]] static auto init(dreadstd::mm::PhysAddr carve_base,
                                   dreadstd::core::Span<UsableRange const> map,
                                   dreadstd::core::u8* hhdm_base) noexcept
        -> FrameAllocator;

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
        -> dreadstd::core::Result<dreadstd::mm::PhysAddr,
                                  dreadstd::mm::PageError>;

    /// PageSource: returns a run obtained from `alloc_pages`.
    ///
    /// @param address the first frame of the run
    /// @param count the run's frame count
    /// @return `Unit`; a double free or a bad count traps
    auto free_pages(dreadstd::mm::PhysAddr address,
                    dreadstd::core::usize count) noexcept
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
        -> dreadstd::core::Result<dreadstd::mm::PhysAddr,
                                  dreadstd::mm::PageError>;

    /// LargePageSource: returns a run obtained from the sized `alloc_pages`.
    ///
    /// @param address the first byte of the run
    /// @param count the run's page count
    /// @param size the size the run was allocated in
    /// @return `Unit`; a double free or a bad count traps
    auto free_pages(dreadstd::mm::PhysAddr address,
                    dreadstd::core::usize count,
                    dreadstd::mm::PageSize size) noexcept
        -> dreadstd::core::Unit;

    /// @param address an address this allocator handed out
    /// @return the node it is on; v1 always `{0}`
    [[nodiscard]] static auto node_of(dreadstd::mm::PhysAddr address) noexcept
        -> dreadstd::mm::NodeId;

    /// @param address an address this allocator handed out
    /// @return the page size it was handed out in
    [[nodiscard]] auto page_size_of(dreadstd::mm::PhysAddr address) noexcept
        -> dreadstd::mm::PageSize;

private:
    static constexpr dreadstd::core::u64 K_CHUNK{2UL * 1024 * 1024};
    static constexpr dreadstd::core::u16 K_FRAMES_PER_CHUNK{512};
    static constexpr dreadstd::core::u16 K_CHUNKS_PER_REGION{512};

    /// Zeroes the metadata carve and fills the tables for `map`.
    [[nodiscard]] static auto
    fill_tables(dreadstd::mm::PhysAddr carve_base,
                dreadstd::core::Span<UsableRange const> map,
                dreadstd::core::u8* hhdm_base) noexcept -> Tables;

    FrameAllocator(Tables tables, dreadstd::core::u8* hhdm_base) noexcept;

    /// Claims one fully-free chunk as a single Huge2m page.
    auto claim_chunk_huge(dreadstd::core::u64& out_address) noexcept -> bool;
    /// Claims one fully-free region's chunks and its word as a Huge1g page.
    auto claim_region_huge(dreadstd::core::u64& out_address) noexcept -> bool;
    /// Rolls the chunks a lost Huge1g race claimed back to fully-free.
    auto roll_back_claimed_chunks(dreadstd::core::u64 first_chunk,
                                  dreadstd::core::u64 claimed) noexcept
        -> dreadstd::core::Unit;
    /// Restores every chunk of `region` from the huge flag to fully-free.
    auto restore_region_chunks(dreadstd::core::u64 region) noexcept
        -> dreadstd::core::Unit;
    /// Publishes the Huge2m span at `address` back to fully-free and zeroes it.
    auto unmap_chunk_huge(dreadstd::core::u64 address) noexcept
        -> dreadstd::core::Unit;
    /// Publishes the Huge1g span at `address` back to fully-free and zeroes it.
    auto unmap_region_huge(dreadstd::core::u64 address) noexcept
        -> dreadstd::core::Unit;

    ChunkBits* m_bits{nullptr};
    ChunkEntry* m_entries{nullptr};
    RegionEntry* m_regions{nullptr};
    dreadstd::core::u64 m_chunk_count{0};
    dreadstd::core::u64 m_region_count{0};
    dreadstd::core::u8* m_hhdm_base{nullptr};
    /// Hint on its own cache line so hint writes do not invalidate the table
    /// pointers line.
    dreadstd::core::CacheLine<dreadstd::sync::Atomic<dreadstd::core::u64>>
        m_hint{};
};
} // namespace dreados::mm
