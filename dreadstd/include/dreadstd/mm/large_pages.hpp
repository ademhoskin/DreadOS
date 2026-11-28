#pragma once

/// @file large_pages.hpp
/// @brief The contract a kernel's large-page, node-placed allocator satisfies, and the page sizes
/// it is asked for.
///
/// `pages.hpp` names a source of `PAGE_SIZE` frames and nothing else. A run of 2 MiB or 1 GiB
/// frames, or a run that has to come from a named node, is a different request: the caller that
/// wants one names the size and the node, and `LargePageSource<L>` is the shape that request has.
/// `alloc_pages(count, size, node)` returns a `Result<PhysAddr, PageError>`, `free_pages` takes the
/// same run back, and `node_of`/`page_size_of` answer what an address already is.
///
/// **The size and the node are arguments, and the answer is neither.** `PageSize` names the three
/// sizes a source can be asked for and `page_bytes` gives the byte count of each, so a caller's
/// arithmetic is in bytes while the request is in frames of a named size. `NodeId` carries the node
/// the source was asked for and the node it reports.
///
/// **Nothing here is a topology.** dreadstd does not parse SRAT or SLIT and keeps no free counts:
/// the kernel owns both, and this header only names the node a request carries and the node a
/// source reports. What "the node of this address" means is the source's knowledge, not this
/// header's.
///
/// **Nothing here allocates and nothing here maps.** As in `pages.hpp`, the address is physical,
/// the page tables are the kernel's, and this header has no way to install a mapping.
///
/// **The placement is a type, not an argument.** `alloc_node_run` is the only way to obtain a
/// `NodeRun<L, Node, Size>`, and it asks the source for pages of that size on that node and then
/// cross-checks the source's own `node_of` and `page_size_of` answers. `NodePool<T, N, Node, Size>`
/// is constructed from such a run and from nothing else, and hands out `NodeSlot<T, Node, Size>`,
/// so a buffer allocated on another node, or in another page size, is a different type: a pool of
/// one node cannot be built from, or filled with, the buffer of another. That is the point of
/// carrying the policy in the type -- a foreign buffer is not rejected on a datapath, it cannot be
/// spelled.
///
/// @unc Whether a source honours the node and the size it was asked for is cross-checked once, at
/// mint: `alloc_node_run` asks the source's own `node_of` and `page_size_of` about the address it
/// was handed and traps when either contradicts the request. That is the source's word about its
/// own answer, not an independent proof, and a source that reports the node and size it was asked
/// for and then hands out a frame from elsewhere is caught by nothing. Alignment, contiguity,
/// zeroing and ownership are the source's promise for the same reason.
///
/// A `NodePool` asks the source once, where the run is minted, and never again: a source that
/// answers correctly once and lies later is caught by nothing here. The type stops a foreign
/// *run* reaching the wrong pool; it does not stop a source lying. A `NodeRun` is trivially
/// copyable -- `Result` stores it -- so copying one and building two pools from it gives two free
/// lists over the same bytes, and a slot released twice corrupts one of them; nothing detects a
/// double release, and nothing detects a slot from a second pool of the same type being released
/// into this one's free list. A `T*` taken from `get()` carries no node, so storing it away and
/// using it elsewhere is a plain pointer with no proof attached. And nothing begins a `T`'s
/// lifetime here: a slot is bytes of the run, so `T` is required to be trivially copyable and zero
/// bits -- what the source's zeroing leaves -- are assumed to be a valid `T`, which is true of the
/// integers and false of anything that reads its bytes as a pointer. Finally, a pool holds a view:
/// the run and the mapping of the physical address it names must outlive the pool, and nothing here
/// orders those lifetimes or maps the address.

#include <dreadstd/core/byte_cast.hpp>
#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/mm/addr.hpp>
#include <dreadstd/mm/pages.hpp>

namespace dreadstd::mm
{
using dreadstd::core::ByteViewable;
using dreadstd::core::Result;
using dreadstd::core::Span;
using dreadstd::core::contract_violation;
using dreadstd::core::detail::is_same_v;
using dreadstd::core::from_address;
using dreadstd::core::u16;
using dreadstd::core::u8;
using dreadstd::core::usize;
/// The page sizes a `LargePageSource` can be asked for.
enum class PageSize : u8
{
    Base4k,  ///< the base page, `PAGE_SIZE` bytes
    Huge2m,  ///< 2 MiB
    Huge1g   ///< 1 GiB
};

/// The size of one page of `size`, in bytes.
///
/// @param size the page size wanted
/// @return the byte count of one such page
[[nodiscard]] constexpr auto page_bytes(PageSize size) noexcept -> usize
{
    switch (size)
    {
    case PageSize::Base4k:
        return 4096;
    case PageSize::Huge2m:
        return 2'097'152;
    case PageSize::Huge1g:
        return 1'073'741'824;
    }
    return PAGE_SIZE;
}

// Every size is a page-sized power of two: a page count multiplied by a byte count relies on both.
static_assert(page_bytes(PageSize::Base4k) >= PAGE_SIZE &&
                  (page_bytes(PageSize::Base4k) & (page_bytes(PageSize::Base4k) - 1)) == 0,
              "the base size is a power of two and no smaller than the base page");
static_assert(page_bytes(PageSize::Huge2m) >= PAGE_SIZE &&
                  (page_bytes(PageSize::Huge2m) & (page_bytes(PageSize::Huge2m) - 1)) == 0,
              "the 2 MiB size is a power of two and no smaller than the base page");
static_assert(page_bytes(PageSize::Huge1g) >= PAGE_SIZE &&
                  (page_bytes(PageSize::Huge1g) & (page_bytes(PageSize::Huge1g) - 1)) == 0,
              "the 1 GiB size is a power of two and no smaller than the base page");

/// A NUMA node number, as the firmware and the kernel spell it.
struct NodeId
{
    u16 value;  ///< the node's number
};

static_assert(sizeof(NodeId) == 2, "a node number is one halfword, so it travels by value");
static_assert(sizeof(PageSize) == 1, "three enumerators fit in a byte");

/// A large-page, node-placed frame allocator: `count` frames of `size` bytes on `node`.
///
/// The shape is the contract, as `PageSource` is for base pages. `alloc_pages` takes the count, the
/// page size and the node the run has to be on, and returns the `PhysAddr` of the first byte of the
/// first frame, or the reason no run was handed out. `free_pages` takes that address, that count
/// and that size back. `node_of` and `page_size_of` report what an address the source handed out
/// already is, so a consumer can check the buffer it was given rather than trust it.
///
/// All four are `noexcept`: allocation failure is the `Result`'s job, and a source that has to
/// react to an invariant it cannot express traps rather than returns an error its caller cannot
/// fix.
///
/// @tparam L the candidate large-page source
template<typename L>
concept LargePageSource =
    requires(L& s, usize count, PageSize size, NodeId node, PhysAddr address) {
        { s.alloc_pages(count, size, node) } noexcept;
        { s.free_pages(address, count, size) } noexcept;
        { s.node_of(address) } noexcept;
        { s.page_size_of(address) } noexcept;
        requires is_same_v<decltype(s.alloc_pages(count, size, node)), Result<PhysAddr, PageError>>;
        requires is_same_v<decltype(s.free_pages(address, count, size)), void>;
        requires is_same_v<decltype(s.node_of(address)), NodeId>;
        requires is_same_v<decltype(s.page_size_of(address)), PageSize>;
    };

/// Whether two node numbers name the same node.
///
/// @param lhs the first node
/// @param rhs the second node
/// @return whether they carry the same number
[[nodiscard]] constexpr auto same_node(NodeId lhs, NodeId rhs) noexcept -> bool
{
    return lhs.value == rhs.value;
}

template<LargePageSource L, NodeId Node, PageSize Size> class NodeRun;

/// Allocates `pages` frames of `Size` bytes on node `Node`, or says why none were handed out.
///
/// The one way to obtain a `NodeRun`, and so the one way to build a `NodePool`: the run's type
/// carries the node and the page size that were asked for, which is what a pool of another node or
/// another size cannot be constructed from.
///
/// @tparam Node the node the run has to be on
/// @tparam Size the page size the run has to be in
/// @tparam L the source to allocate from
/// @param source the source to allocate from
/// @param pages the number of frames wanted
/// @return the run, or the source's reason for none
/// @post on success `source.node_of(address)` is `Node` and `source.page_size_of(address)` is
/// `Size`; a source that answers otherwise contradicted its own arguments, so it traps here rather
/// than return an error its caller cannot act on
/// @post on success `pages` is nonzero: a run of no pages is not a run
/// @note The node and the size are checked once, here, and not per slot; a source that answers
/// correctly once and wrongly later is caught by nothing
/// @note `pages == 0` is refused by the source or traps here as a source that contradicted the
/// request, because the type cannot say "a run of no pages"
template<NodeId Node, PageSize Size, LargePageSource L>
[[nodiscard]] auto alloc_node_run(L& source, usize pages) noexcept
    -> Result<NodeRun<L, Node, Size>, PageError>;

/// `Size` pages on node `Node`, allocated by `L`: the proof a `NodePool` is built from.
///
/// The node and the page size are template parameters, so a run from another node or another size
/// is another type and no pool can be built from it. A default-constructed run is empty -- it names
/// no pages, which is what a run that was never minted is -- and no pool can be built from that
/// either.
///
/// @tparam L the source that allocated the run
/// @tparam Node the node the source was asked for, and reported
/// @tparam Size the page size the source was asked for, and reported
/// @note Trivially copyable, because `Result` stores both arms; copying it does not copy the pages
/// and does not make a second proof, which is what `@unc` on this header is about
/// @note Not owning: the pages stay the source's to free, and nothing here frees them
/// @note `NodeRun{}` is the only state a caller can build: the constructor that fills one is
/// private and `alloc_node_run` is its only friend
/// @note `bytes()` is the page count times `page_bytes(Size)`, so it cannot wrap for a page count a
/// source could actually hand out
template<LargePageSource L, NodeId Node, PageSize Size> class NodeRun
{
public:
    /// An empty run: no pages, and no pool can be built from it.
    constexpr NodeRun() noexcept = default;

    /// @return whether this run names no pages
    [[nodiscard]] constexpr auto empty() const noexcept -> bool
    {
        return m_pages == 0;
    }

    /// @return how many `Size`-byte pages the source handed out
    [[nodiscard]] constexpr auto pages() const noexcept -> usize
    {
        return m_pages;
    }

    /// @return how many bytes those pages are
    [[nodiscard]] constexpr auto bytes() const noexcept -> usize
    {
        return m_pages * page_bytes(Size);
    }

    /// @return the first byte of the run, as the source reported it
    [[nodiscard]] constexpr auto address() const noexcept -> PhysAddr
    {
        return m_address;
    }

    /// @return the node this run was allocated on and the source reported
    [[nodiscard]] static constexpr auto node() noexcept -> NodeId
    {
        return Node;
    }

    /// @return the page size this run was allocated in and the source reported
    [[nodiscard]] static constexpr auto page_size() noexcept -> PageSize
    {
        return Size;
    }

private:
    template<NodeId Wanted_Node, PageSize Wanted_Size, LargePageSource Source>
    friend auto alloc_node_run(Source& source, usize pages) noexcept
        -> Result<NodeRun<Source, Wanted_Node, Wanted_Size>, PageError>;

    /// @param address the first byte of the run
    /// @param pages how many pages it is; nonzero, because a run of no pages is not a run
    constexpr NodeRun(PhysAddr address, usize pages) noexcept : m_address(address), m_pages(pages)
    {
    }

    PhysAddr m_address{};  ///< the first byte of the run
    usize m_pages = 0;     ///< the run's length in `Size` pages; zero means unminted
};

template<NodeId Node, PageSize Size, LargePageSource L>
[[nodiscard]] auto alloc_node_run(L& source, usize pages) noexcept
    -> Result<NodeRun<L, Node, Size>, PageError>
{
    auto const handed_out = source.alloc_pages(pages, Size, Node);
    if (!handed_out.has_value())
    {
        return Result<NodeRun<L, Node, Size>, PageError>::err(handed_out.error());
    }
    PhysAddr const address = *handed_out;
    // The request already named the node and the size; these two answer what the source actually
    // gave. A source that contradicts itself has broken the one contract it is the only witness
    // for, so it traps here instead of returning an error the caller has no way to act on.
    if (pages == 0 ||
        !same_node(source.node_of(address), Node) ||
        source.page_size_of(address) != Size)
    {
        contract_violation();
    }
    return Result<NodeRun<L, Node, Size>, PageError>::ok(NodeRun<L, Node, Size>{address, pages});
}

/// One `T` in a `NodePool`, carrying the node and the page size it came from.
///
/// The two template parameters are the point: a slot from a pool of another node, or of another
/// page size, is another type, so `NodePool::release` cannot be handed one and the mistake is a
/// compile error rather than a corrupted free list. There is no public constructor from a `T*`,
/// so a slot exists only because a pool handed one out.
///
/// @tparam T the slot type
/// @tparam Node the node the slot is on
/// @tparam Size the page size the slot's run was allocated in
/// @note One pointer: the node and the size are the type's, not the value's
/// @note Default constructible and empty, because `Result` stores both arms; an empty slot names no
/// buffer, and every accessor's `@pre` is that this is not empty
/// @note Trivially copyable: handing a slot to a consumer copies the pointer and the proof, not the
/// buffer
template<typename T, NodeId Node, PageSize Size> class NodeSlot
{
public:
    /// An empty slot: no buffer.
    constexpr NodeSlot() noexcept = default;

    /// @return the slot's pointer, or `nullptr` when this is empty
    [[nodiscard]] constexpr auto get() const noexcept -> T*
    {
        return m_item;
    }

    /// @return the slot
    /// @pre this is not empty
    [[nodiscard]] constexpr auto operator*() const noexcept -> T&
    {
        return *m_item;
    }

    /// @return the slot
    /// @pre this is not empty
    [[nodiscard]] constexpr auto operator->() const noexcept -> T*
    {
        return m_item;
    }

    /// @return whether this names a slot
    [[nodiscard]] constexpr explicit operator bool() const noexcept
    {
        return m_item != nullptr;
    }

    /// @return the node every slot of this type is on
    [[nodiscard]] static constexpr auto node() noexcept -> NodeId
    {
        return Node;
    }

    /// @return the page size every slot of this type came from
    [[nodiscard]] static constexpr auto page_size() noexcept -> PageSize
    {
        return Size;
    }

private:
    template<typename U, usize M, NodeId Slot_Node, PageSize Slot_Size> friend class NodePool;

    /// @param item a slot of the run the pool was built from
    explicit constexpr NodeSlot(T* item) noexcept : m_item(item)
    {
    }

    T* m_item = nullptr;  ///< the slot, or null when empty
};

/// A fixed free list of `N` `T` slots in a run of `Size` pages on node `Node`.
///
/// The placement policy is carried by the type: the node and the page size are template parameters
/// and the only constructor takes a `NodeRun` of exactly that node and that size, so a pool cannot
/// be built over a buffer from another node or another page size -- the call does not compile, and
/// there is no run-time check because there is nothing left to check. Acquiring hands out a
/// `NodeSlot<T, Node, Size>`, so the release path is refused the same way.
///
/// @tparam T the slot type; a slot is bytes of the run, so `T` is trivially copyable and is never
/// constructed here
/// @tparam N the number of slots; nonzero, and their combined size has to fit the run
/// @tparam Node the node every slot is on
/// @tparam Size the page size the run was allocated in
/// @note Not owning: the run and the mapping of its physical address must outlive the pool, and the
/// pages are the source's to free
/// @note Not thread-safe, as `Pool<T, N>` is: the free list is a plain index stack and no atomic is
/// used anywhere, so one pool per core or an external lock
/// @note Move-only. A move copies the free list, so the moved-from pool still names the same run
/// and must not be used
/// @note An exhausted pool is `PageError::OutOfMemory`, the same refusal a source gives for a run
/// it cannot hand out: there is no fallback policy, because the library keeps no free counts and
/// choosing "here or elsewhere" is the kernel's call
template<typename T, usize N, NodeId Node, PageSize Size> class NodePool final
{
public:
    static_assert(N > 0, "a pool has at least one slot; an empty pool is not a pool");
    static_assert(ByteViewable<T>,
                  "a slot is bytes of the run: T is trivially copyable and not cv-qualified");
    static_assert(sizeof(T) * N / sizeof(T) == N,
                  "N slots of T must be a byte count that does not wrap");
    static_assert(page_bytes(Size) >= alignof(T),
                  "the run starts on a page boundary, so a slot alignment up to a page is met");

    /// Builds the pool over `run`, whose node and page size are this pool's by construction.
    ///
    /// @tparam L the source that minted `run`
    /// @param run a run of at least `N * sizeof(T)` bytes on node `Node`
    /// @post `free_count() == N`
    /// @note A run shorter than `N` slots -- or an empty one -- is a caller bug rather than an
    /// input, so it traps instead of leaving the pool half built
    template<LargePageSource L> explicit NodePool(NodeRun<L, Node, Size> run) noexcept
    {
        if (run.empty() || run.bytes() < N * sizeof(T))
        {
            contract_violation();
        }
        m_slots      = from_address<T>(static_cast<usize>(run.address().to_u64()));
        m_free_count = N;
        for (usize index = 0; index < N; ++index)
        {
            free_stack()[index] = N - 1 - index;
        }
    }

    NodePool(NodePool const&)                    = delete;
    auto operator=(NodePool const&) -> NodePool& = delete;

    NodePool(NodePool&&) noexcept                    = default;
    auto operator=(NodePool&&) noexcept -> NodePool& = default;

    /// @return the number of slots the pool has
    [[nodiscard]] static constexpr auto capacity() noexcept -> usize
    {
        return N;
    }

    /// @return the number of slots currently free
    [[nodiscard]] constexpr auto free_count() const noexcept -> usize
    {
        return m_free_count;
    }

    /// @return the node every slot is on
    [[nodiscard]] static constexpr auto node() noexcept -> NodeId
    {
        return Node;
    }

    /// @return the page size the run was allocated in
    [[nodiscard]] static constexpr auto page_size() noexcept -> PageSize
    {
        return Size;
    }

    /// Takes a free slot, or returns an empty one when every slot is in use.
    ///
    /// This is the hot path, and it is the three operations `Pool::try_acquire` is: one decrement,
    /// one load, one pointer add.
    ///
    /// @return the slot, or an empty slot
    [[nodiscard]] auto try_acquire() noexcept -> NodeSlot<T, Node, Size>
    {
        if (m_free_count == 0)
        {
            return NodeSlot<T, Node, Size>{};
        }
        --m_free_count;
        return NodeSlot<T, Node, Size>{&slots()[free_stack()[m_free_count]]};
    }

    /// Takes a free slot, or says the pool is exhausted.
    ///
    /// @return the slot, or `PageError::OutOfMemory` when every slot is in use
    [[nodiscard]] auto acquire() noexcept -> Result<NodeSlot<T, Node, Size>, PageError>
    {
        if (m_free_count == 0)
        {
            return Result<NodeSlot<T, Node, Size>, PageError>::err(PageError::OutOfMemory);
        }
        --m_free_count;
        return Result<NodeSlot<T, Node, Size>, PageError>::ok(
            NodeSlot<T, Node, Size>{&slots()[free_stack()[m_free_count]]});
    }

    /// Returns a slot to the free list.
    ///
    /// @param slot a slot from this pool, currently acquired
    /// @pre `slot` came from this pool and is not already free
    /// @note A slot of another node or another page size is refused by the compiler rather than
    /// here: it is a different type and this function cannot be called with one
    auto release(NodeSlot<T, Node, Size> slot) noexcept -> void
    {
        free_stack()[m_free_count] = static_cast<usize>(slot.get() - m_slots);
        ++m_free_count;
    }

private:
    /// @return a view over the free-index stack, so indexing happens in `Span`
    [[nodiscard]] constexpr auto free_stack() noexcept -> Span<usize>
    {
        return Span<usize>(m_free_stack, N);
    }

    /// @return a view over the run's slots, so indexing happens in `Span`
    [[nodiscard]] constexpr auto slots() noexcept -> Span<T>
    {
        return Span<T>(m_slots, N);
    }

    T* m_slots = nullptr;     ///< the first slot, inside the run
    usize m_free_stack[N]{};  ///< the free-index stack; entries above the count are stale
    usize m_free_count = 0;   ///< how many entries the stack holds
};
}  // namespace dreadstd::mm
