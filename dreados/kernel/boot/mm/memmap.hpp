#pragma once

/// @file memmap.hpp
/// @brief The boot handoff's memory map, filtered into usable page spans.
///
/// Limine reports one entry per memory-map region; the runtime frame allocator
/// wants page-aligned, sorted, disjoint spans. `build_usable_map` bridges the
/// two: it keeps only usable regions, clips each to whole pages, sorts and
/// merges adjacent or overlapping spans, and bounds the result at
/// `MAX_USABLE_RANGES`. `exclude` carves reserved memory back out afterwards.
///
/// @unc Nothing validates a `BootRegion` beyond the one usable `type`; every
/// other type is dropped, and a malformed usable region traps rather than
/// returning an error. A `UsableMap` whose caller mutates its members breaks
/// the sorted, disjoint invariant `exclude` relies on, and nothing detects it.

#include "dreadstd/core/array.hpp"
#include "dreadstd/core/span.hpp"
#include "dreadstd/core/widths.hpp"
#include "dreadstd/mm/addr.hpp"
#include "kernel/mm/page_alloc.hpp"

namespace dreados::boot::memory
{

/// One memory-map entry, in Limine's field order.
struct BootRegion
{
    dreadstd::core::u64 base{0};   ///< first byte of the region
    dreadstd::core::u64 length{0}; ///< length in bytes
    dreadstd::core::u64 type{0};   ///< Limine memmap type
};

/// Limine's `LIMINE_MEMMAP_USABLE`: memory the kernel may hand out.
inline constexpr dreadstd::core::u64 K_USABLE_TYPE{0};

/// The most usable spans one map can hold after clipping and merging.
inline constexpr dreadstd::core::usize MAX_USABLE_RANGES{128};

/// Usable spans from a memory map, sorted by start and merged.
struct UsableMap
{
    dreadstd::core::Array<dreados::mm::UsableRange, MAX_USABLE_RANGES>
        m_ranges;                     ///< the first `m_count` spans, in order
    dreadstd::core::usize m_count{0}; ///< live spans in `m_ranges`

    /// @return a view of the live spans
    [[nodiscard]] auto span() const noexcept
        -> dreadstd::core::Span<dreados::mm::UsableRange const>;

    /// @return the sum of the live spans' lengths in bytes
    [[nodiscard]] auto bytes_total() const noexcept -> dreadstd::core::u64;
};

/// Filters, clips, sorts and merges a handoff memory map.
///
/// @param regions the boot handoff's regions, in any order
/// @return the usable spans; every span is page-aligned and non-empty
/// @pre no usable entry's `base + length` overflows; a violated precondition
/// traps
/// @pre at most `MAX_USABLE_RANGES` disjoint spans remain after merging; a
/// larger result traps
[[nodiscard]] auto
build_usable_map(dreadstd::core::Span<BootRegion const> regions) noexcept
    -> UsableMap;

/// Removes `[start, start + bytes)` from every span it covers.
///
/// A span containing the removal is split at the interval's edges; a span the
/// interval removes entirely disappears. The result stays sorted and merged.
///
/// @param map the map to shrink
/// @param start the first byte to remove
/// @param bytes the removal length
/// @pre `bytes > 0`
/// @pre `start + bytes` does not overflow
/// @pre the interval lies entirely inside the map's usable spans; a gap traps
/// @pre splitting at `MAX_USABLE_RANGES` traps
/// @post every byte in the interval is gone; no other byte changed
auto exclude(UsableMap& map,
             dreadstd::mm::PhysAddr start,
             dreadstd::core::usize bytes) noexcept -> void;
} // namespace dreados::boot::memory
