#pragma once

/// @file cache.hpp
/// @brief DMA coherence for a buffer the CPU and a device both touch, through a caller-supplied
/// architecture.
///
/// A device that is not cache-coherent reads and writes memory behind the CPU's caches, so a driver
/// has to tell the cache which bytes to write back and which to throw away. dreadstd names no
/// cache, no line size and no instruction: `Arch::flush`, `Arch::invalidate` and `Arch::flush_line`
/// are the kernel's, and this header supplies the three calls and the order they belong in.
///
/// **The ordering contract, in the order a driver performs it:**
///
/// - **The CPU wrote the buffer, the device is about to read it: flush before the device is told to
///   read.** `flush(addr, len)` writes the CPU's dirty lines back to memory, so the device reads
///   the bytes the CPU wrote instead of the stale memory underneath the cache.
/// - **The device wrote the buffer, the CPU is about to read it: invalidate after the device
///   finished writing.** `invalidate(addr, len)` discards the CPU's copies, so the next CPU read
///   fetches the device's bytes instead of the cache's stale ones.
/// - **`flush_line(addr)` is the same write-back for one line**, for a driver that hands the device
///   one descriptor at a time and does not want to compute a range.
///
/// These calls order the cache against memory. They do not order the CPU against the device: the
/// descriptor or doorbell that publishes the buffer is a separate operation (`Mmio::store` with a
/// release ordering, or a fence), and a flush is not a substitute for it. A flush placed after the
/// doorbell is too late, because the device may already have read.
///
/// The calls are `static`: the policy is a type, and it holds no state. The kernel keeps one `Arch`
/// for the whole machine or one per device, whichever its cache hierarchy needs; nothing here
/// assumes either.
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
/// bytes, is `Arch`'s stated contract. Nothing here orders the device's own view
/// of the descriptor, which is the driver's barrier, and no read-back proves the
/// maintenance completed before the doorbell rang.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::mm
{
using dreadstd::core::detail::is_same_v;
using dreadstd::core::usize;
/// An architecture whose data cache can be written back and invalidated by address.
///
/// The three hooks take a byte range, or one address for a single line, and are all `noexcept`: a
/// maintenance call has no failure to report, and a cache operation that could fail would need a
/// result path on the datapath that nothing here provides. They return `void` -- a hook that
/// returned a status would have it dropped on the floor, so the concept refuses one.
///
/// @tparam A the candidate architecture
template<typename A>
concept CacheArch = requires(usize addr, usize len) {
    { A::flush(addr, len) } noexcept;
    { A::invalidate(addr, len) } noexcept;
    { A::flush_line(addr) } noexcept;
    requires is_same_v<decltype(A::flush(addr, len)), void> &&
                 is_same_v<decltype(A::invalidate(addr, len)), void> &&
                 is_same_v<decltype(A::flush_line(addr)), void>;
};

/// The DMA coherence calls a driver makes, over an architecture the kernel supplies.
///
/// Every member is `static` and forwards to `A`: the policy decides nothing, so it needs no object
/// and carries no state, and `CacheMaintenance<Arch>::flush` is the whole surface.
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
    /// @note Call this after writing the buffer and before telling the device to read it. The call
    /// does not publish anything to the device; the doorbell that follows is the caller's.
    static auto flush(usize addr, usize len) noexcept -> void
    {
        A::flush(addr, len);
    }

    /// Discards the CPU's copies of a range so the next read fetches memory.
    ///
    /// @param addr the first byte of the range
    /// @param len the length of the range in bytes
    /// @pre the device has finished writing the range, and no dirty CPU line in it is the caller's
    /// data
    /// @note Call this after the device's completion and before reading the buffer. A line in the
    /// range that the CPU has written and not flushed is discarded with the device's bytes.
    static auto invalidate(usize addr, usize len) noexcept -> void
    {
        A::invalidate(addr, len);
    }

    /// Writes one line back to memory.
    ///
    /// @param addr an address inside the line to write back
    /// @note The same operation as `flush` for the single line `addr` falls in; the line size is
    /// `Arch`'s, not a constant here.
    static auto flush_line(usize addr) noexcept -> void
    {
        A::flush_line(addr);
    }
};
}  // namespace dreadstd::mm
