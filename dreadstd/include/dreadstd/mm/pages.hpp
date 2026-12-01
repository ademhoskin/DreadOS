#pragma once

/// @file pages.hpp
/// @brief The contract a kernel's physical page allocator satisfies: two
/// functions, and the semantics dreadstd assumes of them.
///
/// dreadstd does not allocate pages. The kernel owns the frame allocator, the
/// page tables and the address-space layout, so this header only names the
/// shape its allocator has to have before the library may call it:
/// `PageSource<P>` is a concept with two members, `alloc_pages(count)`
/// returning a `Result<PhysAddr, PageError>` and `free_pages(address, count)`
/// returning `Unit`. A template parameter constrained by it works over the
/// kernel's allocator and over a fake in a test.
///
/// The unit is a frame, not a byte: a request is a count of `PAGE_SIZE` frames,
/// and the answer is the `PhysAddr` of the first byte of the first frame, a
/// multiple of `PAGE_SIZE`. `Pfn` is the frame-number spelling of the same
/// thing, and its conversion to and from `PhysAddr` needs the page size, which
/// is kernel policy. `PAGE_SIZE` is 4096, the base page size of this library's
/// targets: a stated compile-time assumption like `CACHE_LINE`, not a
/// measurement, so a source that hands back 2 MiB frames does not satisfy this
/// contract; large pages are a separate interface. Frames come back zeroed, so
/// a page crossing a process or VM boundary cannot leak the last owner's data;
/// even a caller that forgets to clear its buffer cannot read another context's
/// bytes. Nothing here maps anything: the address is physical and a page table
/// is the kernel's.
///
/// @unc Nothing verifies the contract, and nothing can: the
/// source is the kernel's and this header only names its shape. Whether the
/// returned frames really are `PAGE_SIZE`-aligned, contiguous, zeroed, still
/// owned by the caller and not already freed is the source's promise; a source
/// that returns dirty, overlapping or already-freed frames satisfies
/// `PageSource` exactly and corrupts memory silently. Freeing an address the
/// source did not hand out, freeing the same pair twice, and freeing a count
/// different from the one allocated are all unrepresentable here -- the calls
/// are `PhysAddr` and `usize`, so nothing distinguishes a legal pair from a
/// forged one. A source that can cheaply tell a pair it has already freed from
/// one it has not must trap rather than corrupt silently: a double-free does
/// not just skew the books, it can hand out memory that is still in use. That
/// is the same rule the class states above: a source traps on the invariant it
/// cannot express rather than returning an error its caller cannot fix. A
/// detected double-free is that case. Nor does the concept say anything about
/// concurrency: a source shared between two cores is a race unless the source
/// synchronises itself, and no requirement here forces a source to be callable
/// from interrupt context, so a caller that needs either reads the kernel's
/// allocator and cannot rely on the concept alone. Finally, a `count` so large
/// that `count * PAGE_SIZE` is not representable is only refused if the source
/// checks it; the concept cannot, because `count` is an argument and not a
/// type.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/mm/addr.hpp>

namespace dreadstd::mm
{
using dreadstd::core::Result;
using dreadstd::core::Unit;
using dreadstd::core::detail::is_same_v;
using dreadstd::core::u8;
using dreadstd::core::usize;
/// The base page size frames are counted in.
///
/// 4096 is the x86-64 base page and the size `PhysAddr` arithmetic, the frame
/// allocator and this contract assume. A target whose base page is another size
/// needs the constant changed, and every `static_assert` in `tests/layout.cpp`
/// follows it.
inline constexpr usize PAGE_SIZE{4096};

/// Why `PageSource::alloc_pages` returned nothing.
enum class PageError : u8
{
    OutOfMemory,   ///< no run of that many contiguous frames is free
    InvalidCount,  ///< the count is zero, or its size in bytes is not
                   ///< representable
};

/// A physical frame allocator: `count` contiguous, zeroed, `PAGE_SIZE` frames.
///
/// The shape is the contract. `alloc_pages` returns a `Result`, so "no memory"
/// is a value rather than a null address, and the address it returns is the
/// first byte of the first frame of a `count`-frame run, `PAGE_SIZE`-aligned,
/// contiguous, and zeroed. `free_pages` returns that address and that count to
/// the allocator; it returns `Unit`, the explicit no-value, because there is no
/// failure it could report that the caller could act on.
///
/// Both are `noexcept`: allocation failure is the `Result`'s job, and a source
/// that has to trap on an invariant it cannot express -- freeing an address it
/// never handed out, or a run it has already freed and can cheaply recognise --
/// traps rather than leaves an error for a caller that cannot fix it.
///
/// @tparam P the candidate page source
template<typename P>
concept PageSource = requires(P& source, PhysAddr address, usize count) {
    { source.alloc_pages(count) } noexcept;
    { source.free_pages(address, count) } noexcept;
    requires is_same_v<decltype(source.alloc_pages(count)),
                       Result<PhysAddr, PageError>>;
    requires is_same_v<decltype(source.free_pages(address, count)), Unit>;
};
}  // namespace dreadstd::mm
