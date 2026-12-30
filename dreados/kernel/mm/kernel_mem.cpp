#include "kernel/mm/kernel_mem.hpp"

#include "dreadstd/core/contract.hpp"
#include "dreadstd/mm/addr.hpp"

namespace
{
using dreados::mm::KernelMemory;
constinit KernelMemory g_memory{};
} // namespace

namespace dreados::mm
{
using dreadstd::core::contract_violation;
using dreadstd::mm::PageError;
using dreadstd::mm::PhysAddr;
using dreadstd::core::Result;
using dreadstd::core::u8;
using dreadstd::core::Unit;
using dreados::boot::mm::UsableMap;
using dreadstd::core::usize;

auto KernelMemory::init(UsableMap const& map,
                        PhysAddr carve_base,
                        u8* hhdm_base) noexcept -> Unit
{
    m_map = map;
    m_hhdm_base = hhdm_base;
    m_allocator.attach(carve_base, m_map.span(), hhdm_base);
    m_ready = true;
    return Unit{};
}

auto KernelMemory::alloc_pages(usize count) noexcept
    -> Result<PhysAddr, PageError>
{
    if (!m_ready)
    {
        contract_violation();
    }
    return m_allocator.alloc_pages(count);
}

auto KernelMemory::free_pages(PhysAddr address, usize count) noexcept -> Unit
{
    if (!m_ready)
    {
        contract_violation();
    }
    return m_allocator.free_pages(address, count);
}

auto kernel_memory() noexcept -> KernelMemory&
{
    return g_memory;
}

auto alloc_pages(usize count) noexcept -> Result<PhysAddr, PageError>
{
    return g_memory.alloc_pages(count);
}

auto free_pages(PhysAddr address, usize count) noexcept -> Unit
{
    return g_memory.free_pages(address, count);
}

} // namespace dreados::mm
