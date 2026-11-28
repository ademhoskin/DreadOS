#pragma once

/// @file pages.hpp
/// @brief The contract a kernel's physical page allocator satisfies: two functions, and the
/// semantics dreadstd assumes of them.
///
/// dreadstd does not allocate pages. The kernel owns the frame allocator, the page tables and the
/// address-space layout, so all this header can do is name the shape the kernel's allocator has to
/// have before the rest of the library may call it: `PageSource<P>` is a concept with exactly two
/// members, `alloc_pages(count)` returning a `Result<PhysAddr, PageError>` and
/// `free_pages(address, count)` returning nothing. A template parameter constrained by it works
/// over the kernel's real allocator and over a fake in a test, and this header never names either.
///
/// **The unit is a frame, not a byte.** A request is a count of `PAGE_SIZE` frames, the answer is
/// the `PhysAddr` of the first byte of the first frame, and that address is a multiple of
/// `PAGE_SIZE` because a frame is. `Pfn` is the frame-number spelling of the same thing; the
/// conversion between the two needs the page size, which is kernel policy and not this header's.
///
/// **`PAGE_SIZE` is 4096**, the base page size of this library's targets. It is a stated
/// compile-time assumption, like `CACHE_LINE`, not a measurement: a source that hands back 2 MiB
/// frames does not satisfy this contract. Large pages are a separate interface (T8.05), because a
/// caller that needs them names them.
///
/// **Frames come back zeroed.** Every byte of every returned frame is zero, so a page crossing a
/// process or a VM boundary cannot leak the last owner's data. Zeroing on allocation is the default
/// that fails safe: a caller that forgets to clear its buffer still cannot read another context's
/// bytes, which is the opposite trade from "the caller zeroes it".
///
/// **Nothing here maps anything.** The address is physical, it is not in any address space, and a
/// page table is the kernel's -- this header has no way to install a mapping, and a caller that
/// assumes the returned frame is reachable has skipped the kernel's step.
///
/// @unc Nothing verifies the contract, and nothing can: the
/// source is the kernel's and this header only names its shape. Whether the returned frames really
/// are `PAGE_SIZE`-aligned, contiguous, zeroed, still owned by the caller and not already freed is
/// the source's promise; a source that returns dirty, overlapping or already-freed frames satisfies
/// `PageSource` exactly and corrupts memory silently. Freeing an address the source did not hand
/// out, freeing the same pair twice, and freeing a count different from the one allocated are all
/// unrepresentable here -- the calls are `PhysAddr` and `usize`, so nothing distinguishes a legal
/// pair from a forged one. Nor does the concept say anything about concurrency: a source shared
/// between two cores is a race unless the source synchronises itself, and no requirement here
/// forces a source to be callable from interrupt context, so a caller that needs either reads the
/// kernel's allocator and cannot rely on the concept alone. Finally, a `count` so large that
/// `count * PAGE_SIZE` is not representable is only refused if the source checks it; the concept
/// cannot, because `count` is an argument and not a type.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/mm/addr.hpp>

namespace dreadstd::mm
{
using dreadstd::core::Result;
using dreadstd::core::detail::is_same_v;
using dreadstd::core::u8;
using dreadstd::core::usize;
/// The base page size frames are counted in.
///
/// 4096 is the x86-64 base page and the size `PhysAddr` arithmetic, the frame allocator and this
/// contract assume. A target whose base page is another size needs the constant changed, and every
/// `static_assert` in `tests/layout.cpp` follows it.
inline constexpr usize PAGE_SIZE = 4096;

/// Why `PageSource::alloc_pages` returned nothing.
enum class PageError : u8
{
    OutOfMemory,  ///< no run of that many contiguous frames is free
    InvalidCount  ///< the count is zero, or its size in bytes is not representable
};

/// A physical frame allocator: `count` contiguous, zeroed, `PAGE_SIZE` frames.
///
/// The shape is the contract. `alloc_pages` returns a `Result`, so "no memory" is a value rather
/// than a null address, and the address it returns is the first byte of the first frame of a
/// `count`-frame run, `PAGE_SIZE`-aligned, contiguous, and zeroed. `free_pages` returns that
/// address and that count to the allocator; it returns nothing because there is no failure it could
/// report that the caller could act on.
///
/// Both are `noexcept`: allocation failure is the `Result`'s job, and a source that has to trap on
/// an invariant it cannot express -- freeing an address it never handed out -- traps rather than
/// leaves an error for a caller that cannot fix it.
///
/// @tparam P the candidate page source
template<typename P>
concept PageSource = requires(P& source, PhysAddr address, usize count) {
    { source.alloc_pages(count) } noexcept;
    { source.free_pages(address, count) } noexcept;
    requires is_same_v<decltype(source.alloc_pages(count)), Result<PhysAddr, PageError>>;
    requires is_same_v<decltype(source.free_pages(address, count)), void>;
};
}  // namespace dreadstd::mm
