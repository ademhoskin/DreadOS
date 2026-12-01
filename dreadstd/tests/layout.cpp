// The layout gate: size and alignment claims asserted where the gate runs them.
//
// A `static_assert` inside a test file only runs when that test file is
// compiled, which is fine -- but the claims here are about *types*, and they
// are the ones a kernel depends on: a handle that grew a byte, a Result that
// stopped fitting its tag in padding, an atomic that is not naturally aligned.
// Naming them in one TU makes the whole layout surface checkable at a glance.
//
// Compiled freestanding by `just check-layout`, so it also proves the types
// work with no standard library present.

#include <dreadstd/chrono/time.hpp>
#include <dreadstd/core/align.hpp>
#include <dreadstd/core/array.hpp>
#include <dreadstd/core/bitmap.hpp>
#include <dreadstd/core/defer.hpp>
#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/flags.hpp>
#include <dreadstd/core/handle.hpp>
#include <dreadstd/core/layout.hpp>
#include <dreadstd/core/math.hpp>
#include <dreadstd/core/narrow.hpp>
#include <dreadstd/core/nonnull.hpp>
#include <dreadstd/core/nonzero.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/panic.hpp>
#include <dreadstd/core/platform.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/ring.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/stat_vector.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/io/mmio.hpp>
#include <dreadstd/io/reg.hpp>
#include <dreadstd/mm/addr.hpp>
#include <dreadstd/mm/arena.hpp>
#include <dreadstd/mm/cache.hpp>
#include <dreadstd/mm/large_pages.hpp>
#include <dreadstd/mm/pages.hpp>
#include <dreadstd/mm/pool.hpp>
#include <dreadstd/net/credits.hpp>
#include <dreadstd/net/descriptor.hpp>
#include <dreadstd/net/endpoint.hpp>
#include <dreadstd/net/wire.hpp>
#include <dreadstd/sync/atomic.hpp>
#include <dreadstd/sync/irq.hpp>
#include <dreadstd/sync/locked.hpp>
#include <dreadstd/sync/once.hpp>
#include <dreadstd/sync/seqlock.hpp>
#include <dreadstd/sync/spinlock.hpp>

using dreadstd::mm::Arena;
using dreadstd::sync::Atomic;
using dreadstd::core::Bitmap;
using dreadstd::mm::CacheMaintenance;
using dreadstd::net::detail::CreditCounter;
using dreadstd::net::Credits;
using dreadstd::chrono::Duration;
using dreadstd::net::Endpoint;
using dreadstd::io::Field;
using dreadstd::core::i32;
using dreadstd::core::i64;
using dreadstd::chrono::Instant;
using dreadstd::sync::IrqGuard;
using dreadstd::core::detail::is_same_v;
using dreadstd::sync::Locked;
using dreadstd::io::Mmio;
using dreadstd::mm::NodeId;
using dreadstd::mm::NodePool;
using dreadstd::mm::NodeRun;
using dreadstd::mm::NodeSlot;
using dreadstd::core::NonNull;
using dreadstd::sync::Once;
using dreadstd::mm::PAGE_SIZE;
using dreadstd::mm::PageError;
using dreadstd::mm::PageSize;
using dreadstd::core::panic_hook;
using dreadstd::mm::PhysAddr;
using dreadstd::mm::Pooled;
using dreadstd::core::Q1616;
using dreadstd::io::Register;
using dreadstd::core::Result;
using dreadstd::core::ScopeExit;
using dreadstd::sync::Seqlock;
using dreadstd::core::SourceLocation;
using dreadstd::core::Span;
using dreadstd::sync::Spinlock;
using dreadstd::core::u16;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreadstd::core::usize;
using dreadstd::net::WireReader;
using dreadstd::net::WireWriter;

namespace
{
using dreadstd::core::ArithmeticError;
using dreadstd::core::Array;
using dreadstd::mm::ByteOffset;
using dreadstd::core::CACHE_LINE;
using dreadstd::core::CacheLine;
using dreadstd::net::DescriptorRing;
using dreadstd::core::Flags;
using dreadstd::core::Handle;
using dreadstd::core::NonZero;
using dreadstd::core::Padded;
using dreadstd::mm::Pfn;
using dreadstd::core::RingBuffer;
using dreadstd::core::StatVector;
using dreadstd::core::Unit;
using dreadstd::mm::VirtAddr;

/// A flag enumeration whose underlying type is a word, and one whose is a byte:
/// the two say whether `Flags<E>` costs what `E` costs.
enum class PermWord : u32
{
    read  = 1u,
    write = 2u
};

enum class PermByte : u8
{
    on = 1u
};

struct Frame
{
    u8* data;
};

auto release_frame(Frame* frame) noexcept -> void
{
    (void)frame;
}

// --- Span: two words, no ownership ------------------------------------------
static_assert(sizeof(Span<u8>) == 2 * sizeof(usize),
              "a view is a pointer and a count");
static_assert(sizeof(Span<u8 const>) == sizeof(Span<u8>),
              "const does not cost bytes");
static_assert(alignof(Span<u64>) == alignof(u64*), "a view is pointer-aligned");

// --- Atomic: exactly its value, naturally aligned ---------------------------
static_assert(sizeof(Atomic<u8>) == 1 && alignof(Atomic<u8>) == 1,
              "byte atomic");
static_assert(sizeof(Atomic<u32>) == 4 && alignof(Atomic<u32>) == 4,
              "word atomic");
static_assert(sizeof(Atomic<u64>) == 8 && alignof(Atomic<u64>) == 8,
              "double word atomic");
static_assert(sizeof(Atomic<void*>) == sizeof(void*), "pointer atomic");

// --- Result: both arms plus a tag, inside the padding ----------------------
static_assert(sizeof(Result<u64, ArithmeticError>) == 16,
              "a u64 result is 16 bytes: the tag lives in the padding");
static_assert(sizeof(Result<u8, ArithmeticError>) <= 3,
              "a byte result stays tiny");
// The documented formula is not the sum of the arms: a wide error arm pushes
// the tag past its own alignment. These two are the same fields in the two
// orders, and the sizes differ by a word.
static_assert(sizeof(Result<u64, u8>) == 16,
              "a byte error arm fits the payload's padding");
static_assert(
    sizeof(Result<u8, u64>) == 24,
    "a wide error arm next to a byte payload costs two words, not three bytes");

// --- NonZero: the invariant is free ----------------------------------------
static_assert(sizeof(NonZero<u32>) == sizeof(u32), "NonZero costs no bytes");

// --- Flags: one word, and it is the enumeration's word --------------------
static_assert(sizeof(Flags<PermWord>) == sizeof(u32),
              "a set is the underlying type");
static_assert(alignof(Flags<PermWord>) == alignof(u32),
              "and brings its alignment");
static_assert(sizeof(Flags<PermByte>) == sizeof(u8),
              "an 8-bit enum gives an 8-bit set");
static_assert(alignof(Flags<PermByte>) == alignof(u8),
              "with no alignment added");

// --- basic_addr: one word per space, no alignment added --------------------
static_assert(sizeof(PhysAddr) == sizeof(u64),
              "a physical address is one word");
static_assert(sizeof(VirtAddr) == sizeof(u64), "a virtual address is one word");
static_assert(sizeof(ByteOffset) == sizeof(u64), "a displacement is one word");
static_assert(sizeof(Pfn) == sizeof(u64), "a frame number is one word");
static_assert(alignof(PhysAddr) == alignof(u64),
              "and brings the word's alignment");

// --- Unit: one byte, no alignment -----------------------------------------
static_assert(sizeof(Unit) == 1 && alignof(Unit) == 1,
              "an empty success value is a byte");

// --- Handle: exactly its pointer ------------------------------------------
static_assert(sizeof(Handle<Frame, release_frame>) == sizeof(Frame*),
              "a handle is its pointer: Dispose must carry no state");

// --- stat_vector: N elements plus one length -------------------------------
static_assert(sizeof(StatVector<u8, 16>) == 16 + sizeof(usize),
              "capacity, then the length");
static_assert(sizeof(StatVector<u32, 8>) == 8 * sizeof(u32) + sizeof(usize),
              "the element size does not change the shape");
static_assert(alignof(StatVector<u8, 16>) == alignof(usize),
              "the length sets the alignment");

// --- RingBuffer: buffer, capacity, mask, two indices -----------------------
static_assert(sizeof(RingBuffer) == sizeof(Span<u8>) + 4 * sizeof(usize),
              "ring layout is pinned; padding it to cache lines is a "
              "deliberate future change");
static_assert(alignof(RingBuffer) == alignof(usize), "no surprise alignment");

// --- descriptor_ring: storage, extent, mask, two indices, staged count -----
struct NicDescriptor
{
    u64 buffer;
    u32 length;
    u16 id;
};

static_assert(sizeof(DescriptorRing<NicDescriptor>) ==
                  sizeof(Span<NicDescriptor>) + 5 * sizeof(usize),
              "descriptor ring layout is pinned: storage, extent, mask, head, "
              "tail, staged");
static_assert(alignof(DescriptorRing<NicDescriptor>) == alignof(usize),
              "no surprise alignment");

// --- array: the elements, and nothing else --------------------------------
static_assert(
    sizeof(Array<u32, 4>) == 4 * sizeof(u32),
    "an unfilled array costs exactly its elements: no length, no heap handle");
static_assert(alignof(Array<u32, 4>) == alignof(u32),
              "and brings only the element alignment");
static_assert(sizeof(Array<u8, 1>) == sizeof(u8),
              "a one-element array adds no bytes");
static_assert(sizeof(Array<u64, 8>) == 8 * sizeof(u64),
              "the extent scales the elements, not a field");
// --- CacheLine: two consecutive elements cannot share a line ---------------

static_assert(CACHE_LINE == 64, "the line size the layout gate assumes");
static_assert(alignof(CacheLine<u8>) == CACHE_LINE &&
                  sizeof(CacheLine<u8>) == CACHE_LINE,
              "a byte cache-line value is one line, aligned to it");
static_assert(sizeof(CacheLine<u32>) == CACHE_LINE,
              "a word cache-line value is one line");
struct CacheLinePair
{
    CacheLine<u32> first;
    CacheLine<u32> second;
};
static_assert(sizeof(CacheLinePair) == 2 * CACHE_LINE &&
                  alignof(CacheLinePair) == CACHE_LINE,
              "two consecutive cache-line elements cannot share a line");

// --- Padded: whole lines of size, the value's alignment --------------------
static_assert(sizeof(Padded<u8>) == CACHE_LINE &&
                  alignof(Padded<u8>) == alignof(u8),
              "a padded byte is a line");
static_assert(sizeof(Padded<u32>) == CACHE_LINE &&
                  alignof(Padded<u32>) == alignof(u32),
              "a padded word is a line, word-aligned");
static_assert(sizeof(Padded<u64>) == CACHE_LINE &&
                  alignof(Padded<u64>) == alignof(u64),
              "a padded double word is a line, double-word-aligned");
struct LayoutOneLine
{
    Array<u8, CACHE_LINE> bytes{};
};
struct LayoutLinePlusOne
{
    Array<u8, CACHE_LINE + 1> bytes{};
};
static_assert(sizeof(Padded<LayoutOneLine>) == CACHE_LINE,
              "a whole-line value gains no padding");
static_assert(sizeof(Padded<LayoutLinePlusOne>) == 2 * CACHE_LINE,
              "one byte past a line rounds up to two");
struct PaddedPair
{
    Padded<u32> first;
    Padded<u32> second;
};
static_assert(sizeof(PaddedPair) == 2 * CACHE_LINE,
              "padded elements are a line apart");
}  // namespace

auto main() -> int
{
    return 0;
}

// --- scope_exit: the callable plus one active flag ------------------------
/// The two callable shapes a scope guard stores: a capturing action and an
/// empty one, so the flag's cost is visible with and without padding.
struct DeferAction
{
    u32* counter;

    auto operator()() const noexcept -> void
    {
        ++*counter;
    }
};

struct EmptyDeferAction
{
    auto operator()() const noexcept -> void
    {
    }
};

static_assert(sizeof(ScopeExit<EmptyDeferAction>) == 2,
              "an empty callable and the flag, with no other storage");
static_assert(
    sizeof(ScopeExit<DeferAction>) == 2 * sizeof(usize),
    "a pointer-sized callable plus the flag, padded to its alignment");
static_assert(alignof(ScopeExit<DeferAction>) == alignof(DeferAction),
              "the guard adds no alignment of its own");

// --- mmio: one pointer per register handle --------------------------------
static_assert(sizeof(Mmio<u8>) == sizeof(u8*),
              "a register handle is a pointer");
static_assert(sizeof(Mmio<u16>) == sizeof(u16*),
              "the width does not add storage");
static_assert(sizeof(Mmio<u32>) == sizeof(u32*),
              "a register handle is a pointer");
static_assert(sizeof(Mmio<u64>) == sizeof(u64*),
              "the width does not add storage");
static_assert(alignof(Mmio<u32>) == alignof(u32*),
              "and brings the pointer's alignment");

// --- Register and Field: the handle, plus a type with no storage ----------
static_assert(sizeof(Register<u32>) == sizeof(u32*),
              "a register is its mmio handle");
static_assert(alignof(Register<u32>) == alignof(u32*),
              "no alignment of its own");
static_assert(sizeof(Field<0, 4>) == 1, "a field is a type, not an object");

// --- spinlock: one atomic flag, no owner word -----------------------------
static_assert(sizeof(Spinlock) == 1,
              "a lock is its flag: no owner word, no waiters list");
static_assert(alignof(Spinlock) == 1, "and carries only the flag's alignment");

// --- irq_guard: the saved state and nothing else --------------------------
struct LayoutArch
{
    [[nodiscard]] static auto disable() noexcept -> u64
    {
        return 0;
    }

    static auto restore(u64 state) noexcept -> void
    {
        (void)state;
    }
};

static_assert(sizeof(IrqGuard<LayoutArch>) == sizeof(u64),
              "a guard is the state its architecture handed back, not the "
              "machine's state");
static_assert(alignof(IrqGuard<LayoutArch>) == alignof(u64),
              "with the state's alignment");

// --- Bitmap: one word per 64 bits ------------------------------------------
static_assert(sizeof(Bitmap<1>) == sizeof(u64),
              "a one-bit bitmap is still a word");
static_assert(sizeof(Bitmap<64>) == sizeof(u64), "a full word adds nothing");
static_assert(sizeof(Bitmap<65>) == 2 * sizeof(u64),
              "one bit past a word costs a second");
static_assert(alignof(Bitmap<65>) == alignof(u64),
              "the words set the alignment");

// --- Pooled: the pool it came from, and the slot ---------------------------
static_assert(sizeof(Pooled<u32>) == 2 * sizeof(u32*),
              "an owner is two pointers");
static_assert(alignof(Pooled<u32>) == alignof(u32*),
              "with the pointer alignment");

// --- seqlock: one sequence word ------------------------------------------
static_assert(
    sizeof(Seqlock) == sizeof(Atomic<usize>),
    "a seqlock is its sequence: the data it protects is the caller's");
static_assert(alignof(Seqlock) == alignof(Atomic<usize>),
              "and carries only the counter's alignment");

// --- once: one state byte -------------------------------------------------
static_assert(sizeof(Once) == sizeof(Atomic<u8>),
              "a once flag is its state machine: no callable, no waiter list");
static_assert(alignof(Once) == alignof(Atomic<u8>),
              "and carries only the state byte's alignment");

// --- Locked: the spinlock, padding, then the value ------------------------
static_assert(sizeof(Locked<u32>) == 2 * sizeof(u32),
              "a byte lock, its padding, and the word it protects");
static_assert(alignof(Locked<u32>) == alignof(u32),
              "the value sets the alignment");
static_assert(sizeof(Locked<u64>) == 2 * sizeof(u64),
              "the same shape at double-word width");
static_assert(sizeof(Locked<u8>) == 2 * sizeof(u8),
              "a byte lock and a byte value, no padding");
static_assert(sizeof(Locked<u32>::Guard) == sizeof(void*),
              "a guard is the address of its owner and nothing else");

// --- Duration and Instant: one signed word each, and they are not the same
// word
static_assert(sizeof(Duration) == sizeof(i64),
              "a duration is its nanosecond count, and nothing else");
static_assert(alignof(Duration) == alignof(i64), "with the count's alignment");
static_assert(sizeof(Instant) == sizeof(i64),
              "an instant is one clock reading");
static_assert(alignof(Instant) == alignof(i64), "with the reading's alignment");
static_assert(!is_same_v<Duration, Instant>,
              "distinct types, so neither converts to the other by accident");

// --- Q1616: one 32-bit raw word -------------------------------------------
static_assert(sizeof(Q1616) == sizeof(i32),
              "a fixed-point value is its raw word");
static_assert(alignof(Q1616) == alignof(i32), "with the word's alignment");

// --- credits: one counter word, however many credits ----------------------
static_assert(sizeof(Credits<1>) == sizeof(usize),
              "one credit is one atomic word");
static_assert(sizeof(Credits<64>) == sizeof(usize),
              "the capacity is a type, not storage");
static_assert(sizeof(Credits<1024>) == sizeof(usize),
              "and does not grow with N");
static_assert(alignof(Credits<8>) == alignof(usize), "no surprise alignment");
static_assert(sizeof(CreditCounter) == sizeof(usize),
              "the counter is the word `credits<N>` adds to");

// --- endpoint: two rings and a reference ----------------------------------
static_assert(sizeof(Endpoint<u32, u32>) == 3 * sizeof(void*),
              "two rings and the credit counter, all by reference: the indices "
              "are shared state");
static_assert(alignof(Endpoint<u64, u8>) == alignof(void*),
              "and only the pointers' alignment");

// --- wire: the buffer and the cursor, nothing else ------------------------
static_assert(sizeof(WireWriter) == sizeof(Span<u8>) + sizeof(usize),
              "a writer is the caller's buffer plus how far it got");
static_assert(sizeof(WireReader) == sizeof(Span<u8 const>) + sizeof(usize),
              "a reader is the frame plus how far it got");
static_assert(alignof(WireWriter) == alignof(usize), "no surprise alignment");

// --- arena: the storage view and a cursor ---------------------------------
static_assert(sizeof(Arena) == sizeof(Span<u8>) + sizeof(usize),
              "an arena is its storage view plus a cursor: it owns no memory");
static_assert(sizeof(Arena) == 3 * sizeof(usize), "which is three words");
static_assert(alignof(Arena) == alignof(usize), "no surprise alignment");

// --- pages: the constants the frame contract is written against ----------
static_assert(PAGE_SIZE == 4096,
              "the base page size the physical-frame contract assumes");
static_assert(sizeof(PageError) == 1,
              "a page error is a byte, beside a one-word address");

// --- large_pages: the sizes and the node the large-page contract carries --
static_assert(sizeof(PageSize) == 1, "three page sizes fit in a byte");
static_assert(sizeof(NodeId) == 2,
              "a node number is one halfword, so it travels by value");
static_assert(alignof(NodeId) == alignof(u16),
              "and carries the halfword's alignment");

// --- NodePool: the placement in the type, and what it costs ----------------
// A source with no storage: these are layout claims, so nothing here runs.
struct LayoutLargePageSource
{
    static auto alloc_pages(usize, PageSize, NodeId) noexcept
        -> Result<PhysAddr, PageError>
    {
        return Result<PhysAddr, PageError>::err(PageError::OutOfMemory);
    }

    static auto free_pages(PhysAddr, usize, PageSize) noexcept -> Unit
    {
        return Unit{};
    }

    static auto node_of(PhysAddr) noexcept -> NodeId
    {
        return NodeId{0};
    }

    static auto page_size_of(PhysAddr) noexcept -> PageSize
    {
        return PageSize::Base4k;
    }
};

using LayoutRun  = NodeRun<LayoutLargePageSource, NodeId{0}, PageSize::Base4k>;
using LayoutSlot = NodeSlot<u32, NodeId{0}, PageSize::Base4k>;
using LayoutPool = NodePool<u32, 8, NodeId{0}, PageSize::Base4k>;

static_assert(sizeof(LayoutRun) == sizeof(PhysAddr) + sizeof(usize),
              "a run is the address it starts at and the page count it is");
static_assert(alignof(LayoutRun) == alignof(usize), "no surprise alignment");
static_assert(sizeof(LayoutSlot) == sizeof(u32*),
              "a slot is its pointer: the node and the page size are the "
              "type's, not the value's");
static_assert(
    sizeof(LayoutPool) == 10 * sizeof(usize),
    "a pool of 8 slots is its slot pointer, its free stack and its count");
static_assert(alignof(LayoutPool) == alignof(usize),
              "and carries only a word's alignment");

// --- NonNull: one pointer, and it is never null ---------------------------
static_assert(sizeof(NonNull<u32>) == sizeof(u32*), "a NonNull is its pointer");
static_assert(sizeof(NonNull<u8>) == sizeof(u8*),
              "the pointee's width does not add storage");
static_assert(alignof(NonNull<u32>) == alignof(u32*),
              "and brings only the pointer's alignment");

// --- cache_maintenance: a policy with no state ---------------------------
struct LayoutCacheArch
{
    static auto flush(usize addr, usize len) noexcept -> Unit
    {
        (void)addr;
        (void)len;
        return Unit{};
    }

    static auto invalidate(usize addr, usize len) noexcept -> Unit
    {
        (void)addr;
        (void)len;
        return Unit{};
    }

    static auto flush_line(usize addr) noexcept -> Unit
    {
        (void)addr;
        return Unit{};
    }
};

static_assert(sizeof(CacheMaintenance<LayoutCacheArch>) == 1,
              "the policy forwards to the architecture: it stores nothing");
static_assert(alignof(CacheMaintenance<LayoutCacheArch>) == 1,
              "and asks for no alignment");

// --- panic: a hook is one pointer; a location is two strings and a line ----
static_assert(sizeof(panic_hook) == sizeof(void*),
              "installing a hook is one store, so it costs one pointer");
static_assert(alignof(panic_hook) == alignof(void*),
              "and carries the pointer's alignment");
static_assert(sizeof(SourceLocation) == 3 * sizeof(void*),
              "two compiler strings and a word-wide line, padded to the "
              "pointer's alignment");
static_assert(alignof(SourceLocation) == alignof(void*),
              "the strings set the alignment");
