// The boot bridge from the firmware memory map to usable page spans.

#include "kernel/boot/mm/memmap.hpp"

#include "dreadstd/core/align.hpp"
#include "dreadstd/core/contract.hpp"
#include "dreadstd/core/math.hpp"
#include "dreadstd/core/span.hpp"
#include "dreadstd/core/widths.hpp"
#include "dreadstd/mm/addr.hpp"
#include "dreadstd/mm/pages.hpp"

namespace
{
using dreadstd::core::u64;
using dreados::boot::memory::UsableMap;
using dreados::mm::UsableRange;
using dreadstd::core::usize;

/// @return whether `[base, base + length)` fits in `u64`
[[nodiscard]] auto fits(u64 base, u64 length) noexcept -> bool
{
    return base <= ~u64{0} - length;
}

/// @return the address one past `range`
[[nodiscard]] auto range_end(UsableRange const& range) noexcept -> u64
{
    return range.start.to_u64() + range.bytes;
}

/// Drops the live span at `index`, shifting the tail left.
auto remove_span(UsableMap& map, usize index) noexcept -> void
{
    for (usize next{index + 1}; next < map.m_count; ++next)
    {
        map.m_ranges[next - 1] = map.m_ranges[next];
    }
    --map.m_count;
}

/// Inserts `[lo, hi)` into the map, merging every span it overlaps or touches.
///
/// The scan starts at the first span that reaches `lo` and stops at the first
/// start past `hi`, so an entry that bridges two neighbours absorbs all of
/// them in one step and the live count grows only when nothing merges.
auto insert_span(UsableMap& map, u64 lo, u64 hi) noexcept -> void
{
    using dreadstd::core::contract_violation;
    using dreadstd::core::max;
    using dreados::boot::memory::MAX_USABLE_RANGES;
    using dreadstd::core::min;
    using dreadstd::mm::PhysAddr;

    usize first{0};
    while (first < map.m_count && range_end(map.m_ranges[first]) < lo)
    {
        ++first;
    }
    usize last{first};
    while (last < map.m_count && map.m_ranges[last].start.to_u64() <= hi)
    {
        ++last;
    }

    if (first == last)
    {
        if (map.m_count == MAX_USABLE_RANGES)
        {
            contract_violation();
        }
        for (usize index{map.m_count}; index > first; --index)
        {
            map.m_ranges[index] = map.m_ranges[index - 1];
        }
        map.m_ranges[first] = UsableRange{
            .start = PhysAddr::from_u64(lo),
            .bytes = hi - lo,
        };
        ++map.m_count;
        return;
    }

    u64 const start{min(lo, map.m_ranges[first].start.to_u64())};
    u64 const end{max(hi, range_end(map.m_ranges[last - 1]))};
    map.m_ranges[first] = UsableRange{
        .start = PhysAddr::from_u64(start),
        .bytes = end - start,
    };
    for (usize index{last}; index < map.m_count; ++index)
    {
        map.m_ranges[first + 1 + (index - last)] = map.m_ranges[index];
    }
    map.m_count -= (last - first) - 1;
}
} // namespace

namespace dreados::boot::memory
{
using dreadstd::core::contract_violation;
using dreadstd::mm::PhysAddr;
using dreadstd::core::Span;
using dreadstd::core::u64;
using dreadstd::core::usize;

auto UsableMap::span() const noexcept -> Span<UsableRange const>
{
    return {m_ranges.data(), m_count};
}

auto UsableMap::bytes_total() const noexcept -> u64
{
    u64 total{0};
    for (usize index{0}; index < m_count; ++index)
    {
        total += m_ranges[index].bytes;
    }
    return total;
}

auto build_usable_map(Span<BootRegion const> regions) noexcept -> UsableMap
{
    using dreadstd::core::align_down;
    using dreadstd::core::checked_align_up;
    using dreadstd::mm::PAGE_SIZE;

    UsableMap map{};
    for (BootRegion const& region : regions)
    {
        if (region.type != K_USABLE_TYPE)
        {
            continue;
        }
        if (!fits(region.base, region.length))
        {
            contract_violation();
        }
        u64 const end{region.base + region.length};
        auto const aligned{checked_align_up<PAGE_SIZE>(region.base)};
        if (!aligned.has_value())
        {
            contract_violation();
        }
        u64 const lo{aligned.value()};
        u64 const hi{align_down<PAGE_SIZE>(end)};
        if (hi <= lo)
        {
            continue;
        }
        insert_span(map, lo, hi);
    }
    return map;
}

auto exclude(UsableMap& map, PhysAddr start, usize bytes) noexcept -> void
{
    if (bytes == usize{0})
    {
        contract_violation();
    }
    u64 const lo{start.to_u64()};
    if (!fits(lo, bytes))
    {
        contract_violation();
    }
    u64 const hi{lo + bytes};

    usize index{0};
    while (index < map.m_count && range_end(map.m_ranges[index]) <= lo)
    {
        ++index;
    }
    if (index == map.m_count)
    {
        contract_violation();
    }

    UsableRange& range{map.m_ranges[index]};
    u64 const range_start{range.start.to_u64()};
    u64 const range_stop{range_end(range)};
    if (lo < range_start || hi > range_stop)
    {
        contract_violation();
    }

    if (lo == range_start && hi == range_stop)
    {
        remove_span(map, index);
        return;
    }
    if (lo == range_start)
    {
        range.start = PhysAddr::from_u64(hi);
        range.bytes = range_stop - hi;
        return;
    }
    if (hi == range_stop)
    {
        range.bytes = lo - range_start;
        return;
    }
    if (map.m_count == MAX_USABLE_RANGES)
    {
        contract_violation();
    }
    for (usize next{map.m_count}; next > index + 1; --next)
    {
        map.m_ranges[next] = map.m_ranges[next - 1];
    }
    map.m_ranges[index] = UsableRange{
        .start = PhysAddr::from_u64(range_start),
        .bytes = lo - range_start,
    };
    map.m_ranges[index + 1] = UsableRange{
        .start = PhysAddr::from_u64(hi),
        .bytes = range_stop - hi,
    };
    ++map.m_count;
}
} // namespace dreados::boot::memory
