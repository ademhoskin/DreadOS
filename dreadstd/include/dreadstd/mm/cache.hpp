#pragma once

/// @file cache.hpp
/// @brief DMA coherence for a buffer the CPU and a device both touch, through a
/// caller-supplied architecture.
///
/// A device that is not cache-coherent reads and writes memory behind the CPU's
/// caches, so a driver has to write back the bytes the CPU dirtied and
/// invalidate the bytes a device wrote. dreadstd names no cache, line size or
/// instruction: `Arch::flush`, `Arch::invalidate` and `Arch::flush_line` are
/// the kernel's, and this header supplies the three calls and the order they
/// belong in.
///
/// - **CPU wrote, device is about to read:** `flush(addr, len)` the range
/// before telling the device
///   to read, so it sees the CPU's bytes, not the stale memory under the cache.
/// - **Device wrote, CPU is about to read:** `invalidate(addr, len)` the range
/// after the device
///   finished, so the next CPU read refetches the device's bytes.
/// - `flush_line(addr)` is the same write-back for the single line `addr` falls
/// in.
///
/// These order the cache against memory, not the CPU against the device: the
/// descriptor or doorbell that publishes the buffer is a separate release
/// (`Mmio::store` with a release order, or a fence), and a flush placed after
/// the doorbell is too late. The calls are `static` because the policy is a
/// stateless type.
///
/// @unc Nothing here can tell whether memory is coherent or not:
/// on a machine where the device is coherent the calls are wasted work, and on
/// one where it is not, they are the only thing standing between the driver and
/// stale bytes, and no gate distinguishes the two. A range is not checked for
/// alignment or line coverage either, so this header cannot catch the two
/// mistakes that corrupt neighbours: invalidating a line that holds dirty CPU
/// data the device does not own discards it, and a length that does not cover a
/// partial line at either end leaves that line behind. Whether `Arch` writes
/// back the *whole* line for a partially covered flush, or only the requested
/// bytes, is `Arch`'s stated contract. Nothing here orders the device's own
/// view of the descriptor, which is the driver's barrier, and no read-back
/// proves the maintenance completed before the doorbell rang.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::mm
{
using dreadstd::core::detail::is_same_v;
using dreadstd::core::usize;
using dreadstd::core::Unit;
/// An architecture whose data cache can be written back and invalidated by
/// address.
///
/// The three hooks take a byte range, or one address for a single line, and are
/// all `noexcept`: a maintenance call has no failure to report, and a cache
/// operation that could fail would need a result path on the datapath that
/// nothing here provides. They return `Unit`, the explicit no-value -- a hook
/// that returned a status would have it dropped on the floor, so the concept
/// refuses one.
///
/// @tparam A the candidate architecture
template<typename A>
concept CacheArch = requires(usize addr, usize len) {
    { A::flush(addr, len) } noexcept;
    { A::invalidate(addr, len) } noexcept;
    { A::flush_line(addr) } noexcept;
    requires is_same_v<decltype(A::flush(addr, len)), Unit> &&
                 is_same_v<decltype(A::invalidate(addr, len)), Unit> &&
                 is_same_v<decltype(A::flush_line(addr)), Unit>;
};

/// The DMA coherence calls a driver makes, over an architecture the kernel
/// supplies.
///
/// Every member is `static` and forwards to `A`: the policy decides nothing, so
/// it needs no object and carries no state, and `CacheMaintenance<Arch>::flush`
/// is the whole surface.
///
/// @tparam A the architecture; see `CacheArch`
template<CacheArch A> class CacheMaintenance
{
public:
    /// Writes the CPU's copies of a range back to memory.
    ///
    /// @param addr the first byte of the range
    /// @param len the length of the range in bytes
    /// @pre the range is the caller's to flush
    /// @note Call this after writing the buffer and before telling the device
    /// to read it. The call does not publish anything to the device; the
    /// doorbell that follows is the caller's.
    static auto flush(usize addr, usize len) noexcept -> Unit
    {
        return A::flush(addr, len);
    }

    /// Discards the CPU's copies of a range so the next read fetches memory.
    ///
    /// @param addr the first byte of the range
    /// @param len the length of the range in bytes
    /// @pre the device has finished writing the range, and no dirty CPU line in
    /// it is the caller's data
    /// @note Call this after the device's completion and before reading the
    /// buffer. A line in the range that the CPU has written and not flushed is
    /// discarded with the device's bytes.
    static auto invalidate(usize addr, usize len) noexcept -> Unit
    {
        return A::invalidate(addr, len);
    }

    /// Writes one line back to memory.
    ///
    /// @param addr an address inside the line to write back
    /// @note The same operation as `flush` for the single line `addr` falls in;
    /// the line size is `Arch`'s, not a constant here.
    static auto flush_line(usize addr) noexcept -> Unit
    {
        return A::flush_line(addr);
    }
};
}  // namespace dreadstd::mm
