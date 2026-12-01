// Compile-fail evidence for large_pages.hpp's refusals.
//
// A concept is a promise about what a template accepts, and a passing test can
// never prove that an instantiation is rejected: a TU that compiles says
// nothing about a call that must not. So this file is compiled *expecting
// failure*. `just ctest` runs it once per guard through the CMake loop and
// treats the compiler's refusal as the pass: `WILL_FAIL` inverts the exit
// status.
//
// Exactly one `CASE_*` macro is defined per test run, so each refusal is proven
// on its own rather than the first one masking the rest. Delete a requirement
// from the concept and one of these compiles; ctest then fails.

#include <dreadstd/core/result.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/mm/addr.hpp>
#include <dreadstd/mm/large_pages.hpp>
#include <dreadstd/mm/pages.hpp>

using dreadstd::mm::NodeId;
using dreadstd::mm::PageSize;

namespace
{
using dreadstd::mm::LargePageSource;
using dreadstd::mm::PAGE_SIZE;
using dreadstd::mm::PageError;
using dreadstd::mm::PhysAddr;
using dreadstd::core::Result;
using dreadstd::core::u8;
using dreadstd::core::Unit;
using dreadstd::core::usize;

/// A source that only knows base pages: `PageSource`'s shape, with no page size
/// and no node in its arguments. It cannot be asked for a large page at all,
/// which is the whole reason the second contract exists.
struct FourKibOnly
{
    [[nodiscard]] auto alloc_pages(usize count) noexcept
        -> Result<PhysAddr, PageError>
    {
        return Result<PhysAddr, PageError>::ok(PhysAddr::from_u64(count));
    }

    auto free_pages(PhysAddr, usize) noexcept -> Unit
    {
        return Unit{};
    }

    [[nodiscard]] auto node_of(PhysAddr) noexcept -> NodeId
    {
        return NodeId{0};
    }

    [[nodiscard]] auto page_size_of(PhysAddr) noexcept -> PageSize
    {
        return PageSize::Base4k;
    }
};

/// A source that never says what node an address is on: the consumer that has
/// to check placement has nothing to check it against.
struct NoNodeOf
{
    [[nodiscard]] auto alloc_pages(usize, PageSize, NodeId) noexcept
        -> Result<PhysAddr, PageError>
    {
        return Result<PhysAddr, PageError>::ok(PhysAddr::from_u64(0));
    }

    auto free_pages(PhysAddr, usize, PageSize) noexcept -> Unit
    {
        return Unit{};
    }

    [[nodiscard]] auto page_size_of(PhysAddr) noexcept -> PageSize
    {
        return PageSize::Base4k;
    }
};

/// A source with a page in it, so a `NodeRun` can be minted from it. It serves
/// base pages on node 0; which node or which size is *not* what the refusals
/// below are about.
struct SmallSource
{
    u8 arena[PAGE_SIZE]{};

    [[nodiscard]] auto alloc_pages(usize count, PageSize size,
                                   NodeId node) noexcept
        -> Result<PhysAddr, PageError>
    {
        using dreadstd::core::u64;
        (void)count;
        (void)size;
        (void)node;
        return Result<PhysAddr, PageError>::ok(PhysAddr::from_u64(
            static_cast<u64>(reinterpret_cast<usize>(&arena[0]))));
    }

    auto free_pages(PhysAddr, usize, PageSize) noexcept -> Unit
    {
        return Unit{};
    }

    [[nodiscard]] auto node_of(PhysAddr) noexcept -> NodeId
    {
        return NodeId{0};
    }

    [[nodiscard]] auto page_size_of(PhysAddr) noexcept -> PageSize
    {
        return PageSize::Base4k;
    }
};

/// The only way the concept is meant to be used: as a constraint on the type
/// that owns the buffer.
///
/// @tparam L a large-page source
/// @param source the source to allocate from
/// @return one 2 MiB page on node 0
template<LargePageSource L>
auto alloc_huge(L& source) -> Result<PhysAddr, PageError>
{
    return source.alloc_pages(1, PageSize::Huge2m, NodeId{0});
}
}  // namespace

auto main() -> int
{
    using dreadstd::mm::alloc_node_run;
    using dreadstd::mm::NodePool;
    using dreadstd::mm::NodeSlot;
    using dreadstd::core::u32;
#if defined(CASE_LARGE_PAGES_FOUR_KIB_ONLY)
    // A source that only allocates base pages satisfies `PageSource` and not
    // this: the constraint has no argument in which a size or a node could
    // travel.
    FourKibOnly source;
    return static_cast<int>(alloc_huge(source).has_value());
#elif defined(CASE_LARGE_PAGES_NO_NODE_OF)
    // Nothing reports the node of an address, so a buffer's placement cannot be
    // checked.
    NoNodeOf source;
    return static_cast<int>(alloc_huge(source).has_value());
#elif defined(CASE_LARGE_PAGES_POOL_FOREIGN_NODE)
    // The run was minted on node 0 and the pool is built for node 1: two types,
    // so the constructor does not accept the run. This is the "unrepresentable,
    // not rejected at run time" claim.
    SmallSource source;
    auto const run{alloc_node_run<NodeId{0}, PageSize::Base4k>(source, 1)};
    NodePool<u32, 4, NodeId{1}, PageSize::Base4k> const pool{*run};
    return static_cast<int>(pool.free_count());
#elif defined(CASE_LARGE_PAGES_POOL_FOREIGN_SIZE)
    // A run of 4 KiB pages and a pool of 2 MiB pages are two types for the same
    // reason.
    SmallSource source;
    auto const run{alloc_node_run<NodeId{0}, PageSize::Base4k>(source, 1)};
    NodePool<u32, 4, NodeId{0}, PageSize::Huge2m> const pool{*run};
    return static_cast<int>(pool.free_count());
#elif defined(CASE_LARGE_PAGES_POOL_UNPROVEN_STORAGE)
    // Storage that no source proved is not something a pool can be built from:
    // there is no constructor taking an address, a pointer or a span.
    SmallSource source;
    NodePool<u32, 4, NodeId{0}, PageSize::Base4k> const pool{&source.arena[0]};
    return static_cast<int>(pool.free_count());
#elif defined(CASE_LARGE_PAGES_POOL_FOREIGN_SLOT)
    // Inserting a slot of another node: the slot's type carries its node, so
    // `release` cannot be called with one from a pool of a different node.
    SmallSource source;
    auto const run{alloc_node_run<NodeId{0}, PageSize::Base4k>(source, 1)};
    NodePool<u32, 4, NodeId{0}, PageSize::Base4k> pool{*run};
    NodeSlot<u32, NodeId{1}, PageSize::Base4k> const foreign{};
    pool.release(foreign);
    return static_cast<int>(pool.free_count());
#else
#error "define exactly one CASE_* macro: this file only exists to fail"
#endif
}
