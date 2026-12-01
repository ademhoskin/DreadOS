// Tests for dreadstd::mm::large_pages -- the contract a kernel's large-page,
// node-placed allocator satisfies.
//
// As in tests/test_pages.cpp, there is no allocator here to test: the header is
// a concept, an enumerator, a byte-count function and a node number. So the
// positive evidence is a mock source -- a fixed run of base pages, a fixed run
// of 2 MiB pages, a record of every call -- driven through the concept, and the
// negative evidence is the concept itself, asked whether it rejects the shape
// `pages.hpp` already accepts: a source with no size and no node argument
// cannot answer a large-page request at all, and a source that cannot say what
// node an address is on cannot be checked by the consumer that cares.
//
// The mock's arena is real bytes, poisoned before every allocation, because
// "the frames come back zeroed" is the one promise in this contract a test can
// observe rather than read.
//
// The second half of the file is about the placement being carried by the type:
// a `NodePool` is built from a `NodeRun`, whose node and page size are template
// parameters, so its slots are the node's own. The pool mock below owns real
// memory in this process -- unlike the arena above, whose `PhysAddr` is a
// number the mock invented -- because a pool dereferences the slots it hands
// out.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/mm/addr.hpp>
#include <dreadstd/mm/large_pages.hpp>
#include <dreadstd/mm/pages.hpp>

#include "death.hpp"
#include <doctest/doctest.h>

using dreadstd::mm::alloc_node_run;
using dreadstd::core::Array;
using dreadstd::core::detail::is_same_v;
using dreadstd::mm::LargePageSource;
using dreadstd::mm::NodeId;
using dreadstd::mm::NodePool;
using dreadstd::mm::NodeRun;
using dreadstd::mm::NodeSlot;
using dreadstd::mm::page_bytes;
using dreadstd::mm::PAGE_SIZE;
using dreadstd::mm::PageError;
using dreadstd::mm::PageSize;
using dreadstd::mm::PageSource;
using dreadstd::mm::PhysAddr;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreadstd::core::usize;

namespace
{
using dreadstd::core::Result;
using dreadstd::core::u16;
using dreadstd::core::Unit;

/// The node the mock serves.
constexpr u16 MOCK_NODE{0};

/// A node the mock does not serve, so "asked for another node" is testable.
constexpr u16 OTHER_NODE{1};

/// The physical base of the mock's arena: 2 MiB-aligned, so a 2 MiB run starts
/// aligned.
constexpr u64 MOCK_BASE{0x1000'0000};

/// How many base pages the mock owns.
constexpr usize BASE_PAGES{4};

/// How many 2 MiB pages the mock owns. One, because a test does not need a
/// gigabyte of arena and a single page is enough to tell "handed out" from
/// "exhausted".
constexpr usize HUGE_PAGES{1};

/// The byte size of the base-page run.
constexpr usize BASE_BYTES{BASE_PAGES * page_bytes(PageSize::Base4k)};

/// The byte size of the 2 MiB run.
constexpr usize HUGE_BYTES{HUGE_PAGES * page_bytes(PageSize::Huge2m)};

/// The byte offset of the 2 MiB run: first in the arena, so it starts at
/// `MOCK_BASE`, which is 2 MiB-aligned.
constexpr usize HUGE_OFFSET{0};

/// The byte offset of the base-page run: after the 2 MiB run, which leaves it
/// page-aligned.
constexpr usize BASE_OFFSET{HUGE_BYTES};

/// The whole arena: the 2 MiB run, then the base-page run.
constexpr usize ARENA_BYTES{BASE_OFFSET + BASE_BYTES};

/// A page source that serves `MOCK_NODE` only, out of a fixed arena, recording
/// every call.
///
/// It is not an allocator: it bumps a cursor and clears the run it hands out,
/// which is exactly what the contract promises and nothing more. The two sizes
/// it has storage for are the two it serves; a 1 GiB request reports
/// `OutOfMemory` because the arena does not have a gigabyte in it, which is a
/// limitation of the mock and not of the contract.
struct MockLargePageSource
{
    /// The node this mock answers for.
    static constexpr u16 k_node{MOCK_NODE};

    Array<u8, ARENA_BYTES>
        arena{};  ///< the storage, as if it were physical memory at `MOCK_BASE`
    usize base_out{0};     ///< base pages currently handed out
    usize huge_out{0};     ///< 2 MiB pages currently handed out
    usize allocs{0};       ///< how many times `alloc_pages` was called
    usize frees{0};        ///< how many times `free_pages` was called
    u64 freed_at{0};       ///< the address the last `free_pages` was given
    usize freed_count{0};  ///< the count the last `free_pages` was given
    PageSize freed_size{
        PageSize::Base4k};  ///< the size the last `free_pages` was given
    NodeId last_node{};     ///< the node the last `alloc_pages` was given
    PageSize last_size{
        PageSize::Base4k};  ///< the size the last `alloc_pages` was given

    /// Fills the arena with a non-zero byte, so a run that comes back zero was
    /// cleared by the source rather than never written.
    auto poison() noexcept -> void
    {
        for (u8& byte : arena)
        {
            byte = 0xFF;
        }
    }

    /// @param address an address this arena covers
    /// @return its byte offset in the arena
    [[nodiscard]] static constexpr auto offset_of(PhysAddr address) noexcept
        -> usize
    {
        return static_cast<usize>(address.to_u64() - MOCK_BASE);
    }

    /// @param offset the first byte of a run
    /// @param length the run's length in bytes
    /// @return whether every byte of the run is zero
    [[nodiscard]] auto run_is_zero(usize offset, usize length) const noexcept
        -> bool
    {
        for (usize i{0}; i < length; ++i)
        {
            if (arena[offset + i] != 0)
            {
                return false;
            }
        }
        return true;
    }

    /// Hands out `count` contiguous, zeroed frames of `size` bytes on `node`.
    ///
    /// @param count the number of frames wanted
    /// @param size the frame size
    /// @param node the node the run has to be on
    /// @return the first frame's address, or why no run was handed out
    [[nodiscard]] auto alloc_pages(usize count, PageSize size,
                                   NodeId node) noexcept
        -> Result<PhysAddr, PageError>
    {
        ++allocs;
        last_node = node;
        last_size = size;
        if (count == 0)
        {
            return Result<PhysAddr, PageError>::err(PageError::InvalidCount);
        }
        // The arena serves one node and two sizes. A node it does not have and
        // a size it has no storage for are both "no run of that many frames is
        // free", which is the only refusal `PageError` offers for them.
        if (node.value != k_node || size == PageSize::Huge1g)
        {
            return Result<PhysAddr, PageError>::err(PageError::OutOfMemory);
        }
        bool const is_base{size == PageSize::Base4k};
        usize& handed_out{is_base ? base_out : huge_out};
        usize const pages{is_base ? BASE_PAGES : HUGE_PAGES};
        usize const offset{is_base ? BASE_OFFSET : HUGE_OFFSET};
        usize const bytes{page_bytes(size)};
        if (count > pages - handed_out)
        {
            return Result<PhysAddr, PageError>::err(PageError::OutOfMemory);
        }
        usize const start{offset + handed_out * bytes};
        for (usize i{0}; i < count * bytes; ++i)
        {
            arena[start + i] = 0;
        }
        handed_out += count;
        u64 const address{MOCK_BASE + static_cast<u64>(start)};
        return Result<PhysAddr, PageError>::ok(PhysAddr::from_u64(address));
    }

    /// Takes `count` frames of `size` bytes back.
    ///
    /// @param address the first frame, as `alloc_pages` returned it
    /// @param count the number of frames
    /// @param size the frame size
    auto free_pages(PhysAddr address, usize count, PageSize size) noexcept
        -> Unit
    {
        ++frees;
        freed_at    = address.to_u64();
        freed_count = count;
        freed_size  = size;
        bool const is_base{size == PageSize::Base4k};
        usize const offset{is_base ? BASE_OFFSET : HUGE_OFFSET};
        usize& handed_out{is_base ? base_out : huge_out};
        // The cursor returns to where the run started: the frames are free
        // again, which is the only thing a source that returns `Unit` can be
        // observed doing.
        handed_out = (offset_of(address) - offset) / page_bytes(size);
        return Unit{};
    }

    /// @param address an address this source handed out
    /// @return the node it is on
    [[nodiscard]] auto node_of(PhysAddr) noexcept -> NodeId
    {
        return NodeId{k_node};
    }

    /// @param address an address this source handed out
    /// @return the page size of the run it belongs to
    [[nodiscard]] auto page_size_of(PhysAddr address) noexcept -> PageSize
    {
        return offset_of(address) >= BASE_OFFSET ? PageSize::Base4k
                                                 : PageSize::Huge2m;
    }
};

/// A source that only knows base pages: `pages.hpp`'s shape, with no size and
/// no node argument, so a large-page request cannot even be spelled against it.
///
/// It has `node_of` and `page_size_of`, so the only thing it is missing is the
/// arguments that carry the size and the node -- the refusal below is about
/// that and not about a source that is broken.
struct FourKibOnlySource
{
    [[nodiscard]] auto alloc_pages(usize count) noexcept
        -> Result<PhysAddr, PageError>
    {
        return Result<PhysAddr, PageError>::ok(
            PhysAddr::from_u64(MOCK_BASE + count));
    }

    auto free_pages(PhysAddr, usize) noexcept -> Unit
    {
        return Unit{};
    }

    [[nodiscard]] auto node_of(PhysAddr) noexcept -> NodeId
    {
        return NodeId{MOCK_NODE};
    }

    [[nodiscard]] auto page_size_of(PhysAddr) noexcept -> PageSize
    {
        return PageSize::Base4k;
    }
};

/// A source that cannot say what node an address is on: the consumer that has
/// to check placement has nothing to check it against.
struct NoNodeOf
{
    [[nodiscard]] auto alloc_pages(usize, PageSize, NodeId) noexcept
        -> Result<PhysAddr, PageError>
    {
        return Result<PhysAddr, PageError>::ok(PhysAddr::from_u64(MOCK_BASE));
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

/// Uses the concept as a constraint, which is the only way it is meant to be
/// used.
///
/// @tparam L a large-page source
/// @param source the source to allocate from
/// @param count the number of frames wanted
/// @param size the frame size
/// @param node the node the run has to be on
/// @return the run, or the source's reason for none
template<LargePageSource L>
auto take(L& source, usize count, PageSize size, NodeId node)
    -> Result<PhysAddr, PageError>
{
    return source.alloc_pages(count, size, node);
}

/// How many 2 MiB pages the pool mock lends out. One, because a test does not
/// need a gigabyte.
constexpr usize POOL_PAGES{1};

/// A source whose arena is real memory in this process, so the `PhysAddr` it
/// reports can be dereferenced and a slot's contents can be read back through
/// the arena.
///
/// It serves 2 MiB pages on `MOCK_NODE` and nothing else, so a pool built over
/// one of its runs has exactly one node and one page size to be wrong about.
struct PoolPageSource
{
    /// The size of the arena in bytes.
    static constexpr usize k_bytes{page_bytes(PageSize::Huge2m)};

    alignas(page_bytes(
        PageSize::Huge2m)) u8 arena[k_bytes]{};  ///< what it lends out
    usize out{0};                                ///< pages handed out

    /// @param offset a byte offset into the arena
    /// @return the address of that byte, as the source reports it
    [[nodiscard]] auto address_of(usize offset) noexcept -> PhysAddr
    {
        return PhysAddr::from_u64(
            static_cast<u64>(reinterpret_cast<usize>(&arena[0])) +
            static_cast<u64>(offset));
    }

    /// Hands out `count` zeroed 2 MiB pages on `MOCK_NODE`.
    ///
    /// @param count the number of pages wanted
    /// @param size the page size wanted
    /// @param node the node wanted
    /// @return the first page's address, or why none was handed out
    [[nodiscard]] auto alloc_pages(usize count, PageSize size,
                                   NodeId node) noexcept
        -> Result<PhysAddr, PageError>
    {
        if (size != PageSize::Huge2m ||
            node.value != MOCK_NODE ||
            count == 0 ||
            count > POOL_PAGES - out)
        {
            return Result<PhysAddr, PageError>::err(PageError::OutOfMemory);
        }
        usize const offset{out * page_bytes(PageSize::Huge2m)};
        out += count;
        return Result<PhysAddr, PageError>::ok(address_of(offset));
    }

    /// @param address a run this source handed out
    /// @param count how many pages it is
    /// @param size the page size it was handed out in
    auto free_pages(PhysAddr address, usize count, PageSize size) noexcept
        -> Unit
    {
        (void)count;
        (void)size;
        out = static_cast<usize>(address.to_u64() - address_of(0).to_u64()) /
              page_bytes(PageSize::Huge2m);
        return Unit{};
    }

    /// @return the node every page this source lends is on
    [[nodiscard]] auto node_of(PhysAddr) noexcept -> NodeId
    {
        return NodeId{MOCK_NODE};
    }

    /// @return the page size every page this source lends is
    [[nodiscard]] auto page_size_of(PhysAddr) noexcept -> PageSize
    {
        return PageSize::Huge2m;
    }
};

/// The arena the pool mock lends from. Namespace scope so it is
/// zero-initialised in `.bss` rather than being two megabytes of test stack.
PoolPageSource POOL_SOURCE;

/// @return the pool mock's arena, with every page free again
auto fresh_pool_source() noexcept -> PoolPageSource&
{
    POOL_SOURCE.out = 0;
    return POOL_SOURCE;
}
}  // namespace

// ---------------------------------------------------------------------------
// The contract's shape
// ---------------------------------------------------------------------------

// The mock satisfies the concept, and it is the only positive evidence there
// is: a source that satisfies it can be called through a template constrained
// by it.
static_assert(LargePageSource<MockLargePageSource>,
              "the four documented members are enough");

// The 4 KiB shape is a legal `PageSource` and not a large-page source, which is
// the whole point of the second contract: what it cannot spell is the size and
// the node, not the allocation.
static_assert(PageSource<FourKibOnlySource>,
              "a base-page source, exactly as pages.hpp asks");
static_assert(!LargePageSource<FourKibOnlySource>,
              "no size and no node argument: a large-page request cannot be "
              "spelled against it");
static_assert(!LargePageSource<NoNodeOf>,
              "nothing reports the node, so nothing can check it");
static_assert(!LargePageSource<int>, "an integer is not a large-page source");

// The sizes are compile-time claims: `tests/layout.cpp` pins the two types'
// sizes, and these pin the byte counts the arithmetic between a page count and
// a page size relies on.
static_assert(page_bytes(PageSize::Base4k) == 4096,
              "the base page is PAGE_SIZE bytes");
static_assert(page_bytes(PageSize::Base4k) == PAGE_SIZE,
              "and it is the frame pages.hpp means");
static_assert(page_bytes(PageSize::Huge2m) == 2'097'152, "2 MiB");
static_assert(page_bytes(PageSize::Huge1g) == 1'073'741'824, "1 GiB");

// `free_pages` reports `Unit`: a failure to free is one the caller has no way
// to act on.
static_assert(is_same_v<decltype(MockLargePageSource{}.free_pages(
                            PhysAddr{}, 0, PageSize::Base4k)),
                        Unit>,
              "free_pages returns Unit, not a status the caller could ignore");

// ---------------------------------------------------------------------------
// Satisfying the contract
// ---------------------------------------------------------------------------

TEST_CASE("page_bytes returns the byte count of each of the three sizes")
{
    CHECK(page_bytes(PageSize::Base4k) == 4096);
    CHECK(page_bytes(PageSize::Huge2m) == 2'097'152);
    CHECK(page_bytes(PageSize::Huge1g) == 1'073'741'824);

    // Each is a page-sized power of two, or a count times a size would not stay
    // aligned.
    CHECK((page_bytes(PageSize::Base4k) & (page_bytes(PageSize::Base4k) - 1)) ==
          0);
    CHECK((page_bytes(PageSize::Huge2m) & (page_bytes(PageSize::Huge2m) - 1)) ==
          0);
    CHECK((page_bytes(PageSize::Huge1g) & (page_bytes(PageSize::Huge1g) - 1)) ==
          0);
}

TEST_CASE("a source satisfying the concept hands out aligned runs of the size "
          "it was asked for")
{
    MockLargePageSource source;

    auto const base{take(source, 2, PageSize::Base4k, NodeId{MOCK_NODE})};
    REQUIRE(base.has_value());
    CHECK(base->to_u64() == MOCK_BASE + BASE_OFFSET);
    CHECK(base->to_u64() % page_bytes(PageSize::Base4k) == 0);
    CHECK(source.last_size == PageSize::Base4k);
    CHECK(source.last_node.value == MOCK_NODE);

    auto const huge{
        take(source, HUGE_PAGES, PageSize::Huge2m, NodeId{MOCK_NODE})};
    REQUIRE(huge.has_value());
    CHECK(huge->to_u64() == MOCK_BASE + HUGE_OFFSET);
    CHECK(huge->to_u64() % page_bytes(PageSize::Huge2m) == 0);

    // The two runs are the caller's to tell apart, and the source says which is
    // which.
    CHECK(source.page_size_of(*base) == PageSize::Base4k);
    CHECK(source.page_size_of(*huge) == PageSize::Huge2m);
}

TEST_CASE("the frames a source hands out come back zeroed")
{
    MockLargePageSource source;
    source.poison();

    auto const base{take(source, 2, PageSize::Base4k, NodeId{MOCK_NODE})};
    REQUIRE(base.has_value());
    CHECK(source.run_is_zero(MockLargePageSource::offset_of(*base),
                             2 * page_bytes(PageSize::Base4k)));

    auto const huge{take(source, 1, PageSize::Huge2m, NodeId{MOCK_NODE})};
    REQUIRE(huge.has_value());
    CHECK(source.run_is_zero(MockLargePageSource::offset_of(*huge),
                             page_bytes(PageSize::Huge2m)));

    // The poison really was there: a run the source did not touch is still
    // dirty.
    CHECK_FALSE(
        source.run_is_zero(BASE_OFFSET + 2 * page_bytes(PageSize::Base4k),
                           page_bytes(PageSize::Base4k)));
}

TEST_CASE("the node a request names is the node it is answered on")
{
    MockLargePageSource source;

    auto const local{take(source, 1, PageSize::Base4k, NodeId{MOCK_NODE})};
    REQUIRE(local.has_value());
    CHECK(source.node_of(*local).value == MOCK_NODE);

    // A node this source does not serve is refused rather than served from the
    // wrong one: the concept cannot express "wrong node", so the only honest
    // answer is no run at all.
    auto const foreign{take(source, 1, PageSize::Base4k, NodeId{OTHER_NODE})};
    REQUIRE_FALSE(foreign.has_value());
    CHECK(foreign.error() == PageError::OutOfMemory);
}

TEST_CASE("a count of zero, a size with no storage and an exhausted run all "
          "report a PageError")
{
    MockLargePageSource source;

    auto const zero{take(source, 0, PageSize::Base4k, NodeId{MOCK_NODE})};
    REQUIRE_FALSE(zero.has_value());
    CHECK(zero.error() == PageError::InvalidCount);

    // The mock has no gigabyte of arena; the contract's refusal for "no run" is
    // the same one.
    auto const gigabyte{take(source, 1, PageSize::Huge1g, NodeId{MOCK_NODE})};
    REQUIRE_FALSE(gigabyte.has_value());
    CHECK(gigabyte.error() == PageError::OutOfMemory);

    auto const everything{
        take(source, HUGE_PAGES, PageSize::Huge2m, NodeId{MOCK_NODE})};
    REQUIRE(everything.has_value());
    auto const past_the_end{
        take(source, 1, PageSize::Huge2m, NodeId{MOCK_NODE})};
    REQUIRE_FALSE(past_the_end.has_value());
    CHECK(past_the_end.error() == PageError::OutOfMemory);
}

TEST_CASE("free_pages returns Unit and gives the run back")
{
    MockLargePageSource source;

    auto const run{
        take(source, HUGE_PAGES, PageSize::Huge2m, NodeId{MOCK_NODE})};
    REQUIRE(run.has_value());
    REQUIRE_FALSE(
        take(source, 1, PageSize::Huge2m, NodeId{MOCK_NODE}).has_value());

    source.free_pages(*run, HUGE_PAGES, PageSize::Huge2m);
    CHECK(source.frees == 1);
    CHECK(source.freed_at == run->to_u64());
    CHECK(source.freed_count == HUGE_PAGES);
    CHECK(source.freed_size == PageSize::Huge2m);

    // The frames are usable again: exhaustion is a count, not a lost run.
    auto const again{take(source, 1, PageSize::Huge2m, NodeId{MOCK_NODE})};
    REQUIRE(again.has_value());
    CHECK(again->to_u64() == run->to_u64());
}

// ---------------------------------------------------------------------------
// The placement is the type
// ---------------------------------------------------------------------------

// The pool mock is a source, so a run can be minted from it.
static_assert(LargePageSource<PoolPageSource>,
              "the pool mock satisfies the contract");

// A run of another node, or of another page size, is another type -- which is
// the whole mechanism: a pool of one node cannot be built from the buffer of
// another because the constructor does not accept it.
// `tests/compile_fail/large_pages_refusals.cpp` is the half that proves it
// fails.
static_assert(!is_same_v<NodeRun<PoolPageSource, NodeId{0}, PageSize::Huge2m>,
                         NodeRun<PoolPageSource, NodeId{1}, PageSize::Huge2m>>,
              "the node is part of the run's type");
static_assert(!is_same_v<NodeRun<PoolPageSource, NodeId{0}, PageSize::Huge2m>,
                         NodeRun<PoolPageSource, NodeId{0}, PageSize::Base4k>>,
              "and so is the page size");

// A slot carries the node and the size too, which is what refuses the insert
// from another node.
static_assert(!is_same_v<NodeSlot<u32, NodeId{0}, PageSize::Huge2m>,
                         NodeSlot<u32, NodeId{1}, PageSize::Huge2m>>,
              "a slot names the node it came from");
static_assert(!is_same_v<NodeSlot<u32, NodeId{0}, PageSize::Huge2m>,
                         NodeSlot<u32, NodeId{0}, PageSize::Base4k>>,
              "and the page size it came from");
static_assert(sizeof(NodeSlot<u32, NodeId{0}, PageSize::Huge2m>) ==
                  sizeof(u32*),
              "a slot is its pointer: the node and the size are the type's, "
              "not the value's");

// An empty run is what a caller can build, and it is not a proof of anything.
static_assert(NodeRun<PoolPageSource, NodeId{0}, PageSize::Base4k>{}.empty(),
              "a default-constructed run names no pages");

TEST_CASE("a node pool hands out slots inside the run a source proved was that "
          "node and size")
{
    using dreadstd::mm::same_node;
    using Slot = NodeSlot<u32, NodeId{MOCK_NODE}, PageSize::Huge2m>;

    PoolPageSource& source{fresh_pool_source()};
    auto const run{alloc_node_run<NodeId{MOCK_NODE}, PageSize::Huge2m>(
        source, POOL_PAGES)};
    REQUIRE(run.has_value());
    CHECK(run->pages() == POOL_PAGES);
    CHECK(run->bytes() == page_bytes(PageSize::Huge2m));
    CHECK(same_node(run->node(), NodeId{MOCK_NODE}));
    CHECK(run->page_size() == PageSize::Huge2m);

    NodePool<u32, 8, NodeId{MOCK_NODE}, PageSize::Huge2m> pool{*run};
    CHECK(pool.capacity() == 8);
    CHECK(pool.free_count() == 8);
    CHECK(same_node(pool.node(), NodeId{MOCK_NODE}));
    CHECK(pool.page_size() == PageSize::Huge2m);

    usize const arena_bytes{PoolPageSource::k_bytes};
    Array<Slot, 8> slots{};
    Array<usize, 8> offsets{};
    for (usize index{0}; index < 8; ++index)
    {
        slots[index] = pool.try_acquire();
        REQUIRE(static_cast<bool>(slots[index]));
        CHECK(slots[index].get() != nullptr);
        CHECK(same_node(Slot::node(), NodeId{MOCK_NODE}));
        CHECK(Slot::page_size() == PageSize::Huge2m);

        // The slot is inside the run, aligned, and the source reports it as the
        // pool's node and page size -- a pool of this node holds only this
        // node's bytes.
        usize const offset{static_cast<usize>(
            reinterpret_cast<u8*>(slots[index].get()) - &source.arena[0])};
        CHECK(offset < arena_bytes);
        CHECK(offset % alignof(u32) == 0);
        PhysAddr const address{source.address_of(offset)};
        CHECK(same_node(source.node_of(address), NodeId{MOCK_NODE}));
        CHECK(source.page_size_of(address) == PageSize::Huge2m);

        // Writing through the slot writes the run: the pool owns no storage of
        // its own.
        *slots[index]  = static_cast<u32>(index) + 1;
        offsets[index] = offset;
        u32 const read_from_run{*reinterpret_cast<u32*>(&source.arena[offset])};
        CHECK(read_from_run == static_cast<u32>(index) + 1);
    }
    CHECK(pool.free_count() == 0);

    // Eight slots, eight distinct places in the run: no slot was handed out
    // twice.
    for (usize left{0}; left < 8; ++left)
    {
        for (usize right{left + 1}; right < 8; ++right)
        {
            CHECK(offsets[left] != offsets[right]);
        }
    }

    // The ninth acquisition is the exhaustion `PageError` names, not a
    // wrap-around.
    auto const past_the_end{pool.acquire()};
    REQUIRE_FALSE(past_the_end.has_value());
    CHECK(past_the_end.error() == PageError::OutOfMemory);
    CHECK_FALSE(static_cast<bool>(pool.try_acquire()));

    // A released slot is the same slot again.
    pool.release(slots[3]);
    CHECK(pool.free_count() == 1);
    auto const again{pool.acquire()};
    REQUIRE(again.has_value());
    CHECK(again->get() == slots[3].get());

    // Everything returns, and the pool is whole again.
    for (usize index{0}; index < 8; ++index)
    {
        if (index != 3)
        {
            pool.release(slots[index]);
        }
    }
    pool.release(*again);
    CHECK(pool.free_count() == 8);
}

TEST_CASE(
    "a pool built from an empty run traps rather than handing out storage")
{
    NodeRun<PoolPageSource, NodeId{MOCK_NODE}, PageSize::Huge2m> const
        unproven{};
    REQUIRE(unproven.empty());
    CHECK(dreadstd_test::dies_by_signal(
        [&unproven]() -> void
        {
            NodePool<u32, 8, NodeId{MOCK_NODE}, PageSize::Huge2m> const pool{
                unproven};
            (void)pool.free_count();
        }));
}

TEST_CASE(
    "a run too short for the pool's slots traps instead of overflowing the run")
{
    // One 2 MiB page holds 262 144 u64 slots and not one more, so 262 145 asks
    // for 8 bytes that are not in the run.
    constexpr usize SLOTS_THAT_FIT{page_bytes(PageSize::Huge2m) / sizeof(u64)};
    PoolPageSource& source{fresh_pool_source()};
    auto const run{alloc_node_run<NodeId{MOCK_NODE}, PageSize::Huge2m>(
        source, POOL_PAGES)};
    REQUIRE(run.has_value());
    CHECK(dreadstd_test::dies_by_signal(
        [&run]() -> void
        {
            NodePool<u64, SLOTS_THAT_FIT + 1, NodeId{MOCK_NODE},
                     PageSize::Huge2m> const pool{*run};
            (void)pool.free_count();
        }));
}
