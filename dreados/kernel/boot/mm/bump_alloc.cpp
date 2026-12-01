#include "kernel/boot/mm/bump_alloc.hpp"

#include "dreadstd/core/align.hpp"
#include "dreadstd/core/layout.hpp"
#include "dreadstd/core/span.hpp"
#include "dreadstd/mm/mem.hpp"

namespace dreados::boot::memory
{

using dreadstd::mm::ByteOffset;
using dreadstd::core::contract_violation;
using dreadstd::mm::PAGE_SIZE;
using dreadstd::mm::PageError;
using dreadstd::mm::PhysAddr;
using dreadstd::core::Result;
using dreadstd::core::u8;
using dreadstd::core::Unit;
using dreadstd::core::usize;

auto BumpAllocator::over(PhysAddr start, usize frames, u8* hhdm_base) noexcept
    -> BumpAllocator
{
    using dreadstd::core::is_aligned;

    if (!is_aligned<PAGE_SIZE>(start.to_u64()) || frames == 0)
    {
        contract_violation();
    }
    return BumpAllocator{start, frames, hhdm_base};
}

auto BumpAllocator::alloc_pages(usize count) noexcept
    -> Result<PhysAddr, PageError>
{
    if (count == 0)
    {
        return Result<PhysAddr, PageError>::err(PageError::InvalidCount);
    }
    if (count > free_frames())
    {
        return Result<PhysAddr, PageError>::err(PageError::OutOfMemory);
    }

    auto const page{m_cursor};
    zero_frames(page, count);
    m_cursor = m_cursor + ByteOffset::from_u64(count * PAGE_SIZE);
    return Result<PhysAddr, PageError>::ok(page);
}

auto BumpAllocator::free_pages([[maybe_unused]] PhysAddr addr,
                               [[maybe_unused]] usize count) noexcept -> Unit
{
    contract_violation();
}

auto BumpAllocator::take_carve_out(usize bytes) noexcept
    -> Result<PhysAddr, PageError>
{
    using dreadstd::core::align_up;
    using dreadstd::core::CACHE_LINE;

    if (bytes == 0)
    {
        return Result<PhysAddr, PageError>::err(PageError::InvalidCount);
    }

    auto const advance{align_up<PAGE_SIZE>(bytes)};
    if (advance > free_frames() * PAGE_SIZE)
    {
        return Result<PhysAddr, PageError>::err(PageError::OutOfMemory);
    }

    // Line-align the cursor within its frame before carving, so the carve-out
    // starts on a cache line and still ends on a frame boundary.
    m_cursor = m_cursor + ByteOffset::from_u64(align_up<CACHE_LINE>(
                              m_cursor.to_u64() % PAGE_SIZE));
    auto const carve{m_cursor};
    m_cursor = m_cursor + ByteOffset::from_u64(advance);
    return Result<PhysAddr, PageError>::ok(carve);
}

auto BumpAllocator::allocated_frames() const noexcept -> usize
{
    return (m_cursor - m_start).to_u64() / PAGE_SIZE;
}

auto BumpAllocator::free_frames() const noexcept -> usize
{
    return (m_end - m_cursor).to_u64() / PAGE_SIZE;
}

BumpAllocator::BumpAllocator(PhysAddr start,
                             usize frames,
                             u8* hhdm_base) noexcept
    : m_start{start}
    , m_end{start + ByteOffset::from_u64(frames * PAGE_SIZE)}
    , m_cursor{start}
    , m_hhdm_base{hhdm_base}
{
}

auto BumpAllocator::zero_frames(PhysAddr page, usize count) noexcept -> Unit
{
    using dreadstd::core::Span;
    using dreadstd::mm::zero;

    zero(Span<u8>{m_hhdm_base + page.to_u64(), count * PAGE_SIZE});
    return Unit{};
}

} // namespace dreados::boot::memory
