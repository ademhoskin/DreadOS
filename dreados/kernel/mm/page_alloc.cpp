// red stub: the operator implements until green per the working agreement

#include "kernel/mm/page_alloc.hpp"

namespace dreados::mm
{
using dreadstd::core::contract_violation;
using dreadstd::mm::NodeId;
using dreadstd::mm::PageError;
using dreadstd::mm::PageSize;
using dreadstd::mm::PhysAddr;
using dreadstd::core::Result;
using dreadstd::core::Span;
using dreadstd::core::u8;
using dreadstd::core::Unit;
using dreadstd::core::usize;

auto FrameAllocator::metadata_for(Span<UsableRange const> map) noexcept -> Metadata
{
    using dreadstd::core::u64;

    u64 const top =
        map.empty() ? u64{0}
                    : map.data()[map.size() - 1].start.to_u64() + map.data()[map.size() - 1].bytes;
    u64 const chunk_count = (top + (K_CHUNK - 1)) / K_CHUNK;
    u64 const region_count = (chunk_count + (K_CHUNKS_PER_REGION - 1)) / K_CHUNKS_PER_REGION;
    auto const raw =
        static_cast<usize>((chunk_count * sizeof(ChunkBits)) + (chunk_count * sizeof(ChunkEntry)) +
                           (region_count * sizeof(RegionEntry)));
    usize const bytes = (raw + usize{7}) & ~usize{7};
    return Metadata{.bytes = bytes, .chunk_count = chunk_count, .region_count = region_count};
}

auto FrameAllocator::tables(void* carve_base, Metadata const& meta) noexcept -> Tables
{
    auto* bytes = static_cast<u8*>(carve_base);
    auto* bits = reinterpret_cast<ChunkBits*>(bytes);
    auto* entries = reinterpret_cast<ChunkEntry*>(bytes + (meta.chunk_count * sizeof(ChunkBits)));
    auto* regions = reinterpret_cast<RegionEntry*>(bytes + (meta.chunk_count * sizeof(ChunkBits)) +
                                                   (meta.chunk_count * sizeof(ChunkEntry)));
    return Tables{
        .bits = bits,
        .entries = entries,
        .regions = regions,
        .chunk_count = meta.chunk_count,
        .region_count = meta.region_count,
    };
}

auto FrameAllocator::init([[maybe_unused]] PhysAddr carve_base,
                          [[maybe_unused]] Span<UsableRange const> map,
                          u8* hhdm_base) noexcept -> FrameAllocator
{
    Tables const no_tables{};
    return {no_tables, hhdm_base};
}

FrameAllocator::FrameAllocator(Tables tables, u8* hhdm_base) noexcept
    : m_bits{tables.bits}
    , m_entries{tables.entries}
    , m_regions{tables.regions}
    , m_chunk_count{tables.chunk_count}
    , m_region_count{tables.region_count}
    , m_hhdm_base{hhdm_base}
{
}

auto FrameAllocator::alloc_pages([[maybe_unused]] usize count) noexcept
    -> Result<PhysAddr, PageError>
{
    (void)m_bits;
    (void)m_entries;
    (void)m_regions;
    (void)m_chunk_count;
    (void)m_region_count;
    (void)m_hint;
    (void)m_hhdm_base;
    return Result<PhysAddr, PageError>::err(PageError::OutOfMemory);
}

auto FrameAllocator::free_pages([[maybe_unused]] PhysAddr address,
                                [[maybe_unused]] usize count) noexcept -> Unit
{
    (void)m_hhdm_base;
    contract_violation();
}

auto FrameAllocator::alloc_pages([[maybe_unused]] usize count,
                                 [[maybe_unused]] PageSize size,
                                 [[maybe_unused]] NodeId node) noexcept
    -> Result<PhysAddr, PageError>
{
    (void)m_hhdm_base;
    return Result<PhysAddr, PageError>::err(PageError::OutOfMemory);
}

auto FrameAllocator::free_pages([[maybe_unused]] PhysAddr address,
                                [[maybe_unused]] usize count,
                                [[maybe_unused]] PageSize size) noexcept -> Unit
{
    (void)m_hhdm_base;
    contract_violation();
}

auto FrameAllocator::node_of([[maybe_unused]] PhysAddr address) noexcept -> NodeId
{
    (void)m_hhdm_base;
    return NodeId{0};
}

auto FrameAllocator::page_size_of([[maybe_unused]] PhysAddr address) noexcept -> PageSize
{
    (void)m_hhdm_base;
    return PageSize::Base4k;
}
} // namespace dreados::mm
