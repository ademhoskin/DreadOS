#pragma once

#include "dreadstd/core/result.hpp"
#include "dreadstd/core/unit.hpp"
#include "dreadstd/core/widths.hpp"
#include "dreadstd/mm/addr.hpp"
#include "dreadstd/mm/pages.hpp"
#include "kernel/boot/mm/memmap.hpp"
#include "kernel/mm/page_alloc.hpp"

namespace dreados::mm
{

/// The kernel's one persistent page allocator, built once during boot.
///
/// @unc Nothing synchronises `init`: it publishes `m_ready` as a plain bool
/// and must run on the single-threaded boot path before any other CPU uses the
/// allocator. Use before `init` traps, but concurrent use or init races are
/// not caught. A forged free, a double free or a count mismatch is the
/// underlying allocator's responsibility. `view_hhdm_base` returns a mutable
/// pointer and the HHDM base is trusted to map physical 0.
class KernelMemory
{
public:
    constexpr KernelMemory() noexcept = default;

    /// Builds the persistent allocator over `map` from the boot carve.
    ///
    /// Calling `init` again re-attaches over existing state: the tables are
    /// rebuilt in the carve and any previously handed-out frames are forgotten,
    /// so it is only valid during single-threaded boot.
    ///
    /// @param map the post-exclude usable spans
    /// @param carve_base physical start of the metadata carve
    /// @param hhdm_base virtual address of physical 0
    /// @pre the carve is at least `FrameAllocator::metadata_for(map).bytes` and
    /// outside every span
    /// @pre the metadata table base, `hhdm_base + carve_base`, is cache-line
    /// aligned (equivalently both `hhdm_base` and `carve_base` are)
    /// @post the allocator is ready and `alloc_pages`/`free_pages` may be
    /// called
    auto init(dreados::boot::mm::UsableMap const& map,
              dreadstd::mm::PhysAddr carve_base,
              dreadstd::core::u8* hhdm_base) noexcept -> dreadstd::core::Unit;

    /// @param count frames wanted, 1 to 64
    /// @return the first frame, or the allocator's refusal
    /// @pre init has run; otherwise traps
    [[nodiscard]] auto alloc_pages(dreadstd::core::usize count) noexcept
        -> dreadstd::core::Result<dreadstd::mm::PhysAddr,
                                  dreadstd::mm::PageError>;

    /// @param address first frame of a run `alloc_pages` returned
    /// @param count the run's frame count
    /// @pre init has run; otherwise traps
    auto free_pages(dreadstd::mm::PhysAddr address,
                    dreadstd::core::usize count) noexcept
        -> dreadstd::core::Unit;

    /// @return the HHDM base passed to `init`, or nullptr before `init`;
    /// the pointer is mutable
    [[nodiscard]] auto view_hhdm_base() const noexcept -> dreadstd::core::u8*
    {
        return m_hhdm_base;
    }

private:
    dreados::mm::FrameAllocator m_allocator{};
    dreadstd::core::u8* m_hhdm_base{nullptr};
    dreados::boot::mm::UsableMap m_map{};
    bool m_ready{false};
};

/// The kernel's one persistent memory state, outliving kmain.
[[nodiscard]] auto kernel_memory() noexcept -> KernelMemory&;

/// Lock-free PageSource entry points over the persistent allocator; never call
/// them from an interrupt path.
[[nodiscard]] auto alloc_pages(dreadstd::core::usize count) noexcept
    -> dreadstd::core::Result<dreadstd::mm::PhysAddr, dreadstd::mm::PageError>;
auto free_pages(dreadstd::mm::PhysAddr address,
                dreadstd::core::usize count) noexcept -> dreadstd::core::Unit;

} // namespace dreados::mm
