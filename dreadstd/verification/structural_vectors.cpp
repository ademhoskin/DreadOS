// structural_vectors.cpp -- the differential vectors for the structural proofs.
//
// This program includes the real headers and prints the answers the C++
// implementations give. The Lean modules in verification/ read the same file,
// recompute each line from their models, and fail on a mismatch. The domain is
// bounded on purpose: finite offset/width/capacity/value tables, not a claim of
// exhaustiveness.
//
// Build (inside `nix develop`):
//   clang++ -std=c++23 -Iinclude verification/structural_vectors.cpp -o build/structural_vectors
// Run:
//   build/structural_vectors > build/structural.vectors

#include <cstdio>
#include <initializer_list>
#include <vector>

#include <dreadstd/addr.hpp>
#include <dreadstd/algo.hpp>
#include <dreadstd/descriptor.hpp>
#include <dreadstd/flags.hpp>
#include <dreadstd/large_pages.hpp>
#include <dreadstd/mempool.hpp>
#include <dreadstd/nums.hpp>
#include <dreadstd/pages.hpp>
#include <dreadstd/reg.hpp>
#include <dreadstd/result.hpp>
#include <dreadstd/ring.hpp>
#include <dreadstd/span.hpp>
#include <dreadstd/stat_vector.hpp>
#include <dreadstd/widths.hpp>

#include "death.hpp"

using dreadstd::u16;
using dreadstd::u32;
using dreadstd::u64;
using dreadstd::u8;

namespace
{
using dreadstd::alloc_node_run;
using dreadstd::Mempool;
using dreadstd::NodeId;
using dreadstd::NodePool;
using dreadstd::NodeRun;
using dreadstd::page_bytes;
using dreadstd::PageError;
using dreadstd::PageSize;
using dreadstd::PhysAddr;
using dreadstd::Result;
using dreadstd::RingBuffer;
using dreadstd::Span;
using dreadstd::usize;

// --- Field ---------------------------------------------------------------

template<typename Word, unsigned Off, unsigned Width>
void emit_field(FILE* out)
{
    using dreadstd::Field;

    if constexpr (Off + Width <= sizeof(Word) * 8)
    {
        using F                 = Field<Off, Width>;
        constexpr unsigned bits = sizeof(Word) * 8;
        Word const mask         = F::template mask<Word>();
        std::fprintf(out, "field_mask %u %u %u %llu\n", bits, Off, Width,
                     static_cast<unsigned long long>(mask));

        Word const words[] = {Word{0}, static_cast<Word>(~Word{0}), mask,
                              static_cast<Word>(mask ^ Word{1})};
        for (Word w : words)
        {
            std::fprintf(out, "field_extract %u %u %u %llu %llu\n", bits, Off, Width,
                         static_cast<unsigned long long>(w),
                         static_cast<unsigned long long>(F::template extract<Word>(w)));
        }

        Word const max  = static_cast<Word>(mask >> Off);
        Word const vals[] = {Word{0}, Word{1}, max, static_cast<Word>(max / 2)};
        for (Word v : vals)
        {
            if (v <= max)
            {
                std::fprintf(
                    out, "field_encode %u %u %u %llu %llu\n", bits, Off, Width,
                    static_cast<unsigned long long>(v),
                    static_cast<unsigned long long>(F::template encode<Word>(v)));
            }
        }
        if (max < static_cast<Word>(~Word{0}))
        {
            // The header traps here; the model's `encode` returns `none`.
            std::fprintf(out, "field_encode %u %u %u %llu trap\n", bits, Off, Width,
                         static_cast<unsigned long long>(max + Word{1}));
        }
    }
}

template<typename Word, unsigned Off, unsigned Width>
void emit_widths(FILE* out)
{
    emit_field<Word, Off, Width>(out);
    if constexpr (Width < 8)
    {
        emit_widths<Word, Off, Width + 1>(out);
    }
}

template<typename Word, unsigned Off>
void emit_offsets(FILE* out)
{
    emit_widths<Word, Off, 1>(out);
    if constexpr (Off < 7)
    {
        emit_offsets<Word, Off + 1>(out);
    }
}

template<typename Word>
void emit_all_fields(FILE* out)
{
    constexpr unsigned bits = sizeof(Word) * 8;
    emit_offsets<Word, 0>(out);
    emit_field<Word, 0, bits>(out);  // full width: the shift guard
    if constexpr (bits > 3)
    {
        emit_field<Word, bits - 3, 3>(out);  // a high field
    }
}

// --- Flags ---------------------------------------------------------------

enum class Perm8 : u8
{
    a = 1,
    b = 2,
    c = 4,
    d = 8,
    e = 16
};
enum class Perm16 : u16
{
    a = 1,
    b = 2,
    c = 4,
    d = 8,
    e = 16
};
enum class Perm32 : u32
{
    a = 1,
    b = 2,
    c = 4,
    d = 8,
    e = 16
};
enum class Perm64 : u64
{
    a = 1,
    b = 2,
    c = 4,
    d = 8,
    e = 16
};

template<typename E>
void emit_flags(FILE* out, unsigned count)
{
    using dreadstd::Flags;

    using F = Flags<E>;
    using W = typename F::bits_type;
    constexpr unsigned width = sizeof(W) * 8;
    u64 state                = 0x9E3779B97F4A7C15ull;
    auto next                = [&state]() -> W
    {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return static_cast<W>(state);
    };

    for (unsigned index = 0; index < count; ++index)
    {
        W const bits       = next();
        W const flag       = next();
        F const set        = F::from_bits(bits);
        F const other      = F::from_bits(next());
        auto const comma   = [](W value)
        { return static_cast<unsigned long long>(value); };

        std::fprintf(out, "flags_contains %llu %llu %s\n", comma(bits), comma(flag),
                     set.contains(static_cast<E>(flag)) ? "true" : "false");
        std::fprintf(out, "flags_with %llu %llu %llu\n", comma(bits), comma(flag),
                     comma((set.with(static_cast<E>(flag))).underlying()));
        std::fprintf(out, "flags_without %u %llu %llu %llu\n", width, comma(bits),
                     comma(flag),
                     comma((set.without(static_cast<E>(flag))).underlying()));
        std::fprintf(out, "flags_or %llu %llu %llu\n", comma(bits), comma(other.underlying()),
                     comma((set | other).underlying()));
        std::fprintf(out, "flags_and %llu %llu %llu\n", comma(bits), comma(other.underlying()),
                     comma((set & other).underlying()));
    }
}

// --- Ring ----------------------------------------------------------------

constexpr usize MAX_CAP = 16;

void advance(RingBuffer& ring, usize count)
{
    u8 scratch[MAX_CAP]{};
    while (count > 0)
    {
        usize const chunk = count < ring.capacity() ? count : ring.capacity();
        usize const put   = ring.push(Span<u8 const>(scratch, chunk));
        usize const got   = ring.pop(Span<u8>(scratch, put));
        count -= got;
    }
}

template<usize Cap>
void emit_ring_state(FILE* out, usize base, usize used)
{
    u8 storage[Cap]{};
    u8 output[Cap]{};

    {
        RingBuffer ring(Span<u8>(storage, Cap));
        advance(ring, base);
        usize const put = ring.push(Span<u8 const>(storage, used));
        (void)put;
        usize const head = base + used;
        usize const tail = base;
        usize const start =
            static_cast<usize>(ring.writable_span().data() - static_cast<u8*>(storage));
        std::fprintf(out, "ring_readable %zu %zu %zu %zu\n", Cap, head, tail, ring.readable());
        std::fprintf(out, "ring_writable %zu %zu %zu %zu\n", Cap, head, tail, ring.writable());
        std::fprintf(out, "ring_slot %zu %zu %zu\n", Cap, head, start);
    }

    for (usize inputLen : {usize{0}, usize{1}, Cap, Cap + 5})
    {
        u8 input[Cap + 5]{};
        RingBuffer ring(Span<u8>(storage, Cap));
        advance(ring, base);
        (void)ring.push(Span<u8 const>(storage, used));
        usize const count = ring.push(Span<u8 const>(input, inputLen));
        std::fprintf(out, "ring_push %zu %zu %zu %zu %zu\n", Cap, base + used, base, inputLen,
                     count);
    }

    for (usize outputLen : {usize{0}, usize{1}, Cap, Cap + 5})
    {
        RingBuffer ring(Span<u8>(storage, Cap));
        advance(ring, base);
        (void)ring.push(Span<u8 const>(storage, used));
        usize const count = ring.pop(Span<u8>(output, outputLen < Cap ? outputLen : Cap));
        std::fprintf(out, "ring_pop %zu %zu %zu %zu %zu\n", Cap, base + used, base, outputLen,
                     count);
    }
}

template<usize Cap>
void emit_ring_cap(FILE* out)
{
    for (usize base : {usize{0}, usize{1}, Cap - 1, Cap, 2 * Cap, 7 * Cap + 3})
    {
        for (usize used = 0; used <= Cap; ++used)
        {
            emit_ring_state<Cap>(out, base, used);
        }
    }
}

void emit_ring(FILE* out)
{
    emit_ring_cap<1>(out);
    emit_ring_cap<2>(out);
    emit_ring_cap<4>(out);
    emit_ring_cap<8>(out);
    emit_ring_cap<16>(out);
}

// --- StatVector ---------------------------------------------------------

template<usize N>
void emit_stat(FILE* out)
{
    using dreadstd::StatVector;

    for (usize len = 0; len <= N; ++len)
    {
        StatVector<u32, N> vec{};
        for (usize index = 0; index < len; ++index)
        {
            (void)vec.push(static_cast<u32>(index + 1));
        }

        bool const was_full  = vec.full();
        bool const was_empty = vec.empty();
        auto popped          = vec;

        if (len == 0)
        {
            std::fprintf(out, "stat_pop %zu 0 trap\n", N);
        }
        else
        {
            u32 const last = popped.pop_back();
            std::fprintf(out, "stat_pop %zu %zu %u %zu\n", N, len,
                         static_cast<unsigned>(last), popped.size());
        }

        auto const pushed = vec.push(static_cast<u32>(len + 1));
        if (pushed.has_value())
        {
            std::fprintf(out, "stat_push %zu %zu %zu\n", N, len, vec.size());
        }
        else
        {
            std::fprintf(out, "stat_push %zu %zu full\n", N, len);
        }

        std::fprintf(out, "stat_full %zu %zu %u\n", N, len, was_full ? 1u : 0u);
        std::fprintf(out, "stat_empty %zu %zu %u\n", N, len, was_empty ? 1u : 0u);
    }
}

void emit_stat_all(FILE* out)
{
    emit_stat<1>(out);
    emit_stat<2>(out);
    emit_stat<4>(out);
    emit_stat<8>(out);
}

// --- algo ----------------------------------------------------------------

using Values = std::initializer_list<int>;

/// Emits a `lower_bound` and a `find` vector over `values`, and a `sort` vector over them. The
/// range `lower_bound` is given is sorted here -- the header's `@pre` -- and the vector records the
/// sorted range, because that is the input the answer belongs to.
void emit_algo(FILE* out, Values values, int value)
{
    using dreadstd::find;
    using dreadstd::lower_bound;
    using dreadstd::sort;

    std::vector<int> sorted(values);
    sort(Span<int>(sorted.data(), sorted.size()));
    std::vector<int> const input(values);

    usize const at =
        lower_bound(Span<int const>(sorted.data(), sorted.size()), value);
    std::fprintf(out, "algo_lower_bound %zu %d", sorted.size(), value);
    for (int element : sorted)
    {
        std::fprintf(out, " %d", element);
    }
    std::fprintf(out, " %zu\n", at);

    auto const found = find(Span<int const>(input.data(), input.size()), value);
    std::fprintf(out, "algo_find %zu %d", input.size(), value);
    for (int element : input)
    {
        std::fprintf(out, " %d", element);
    }
    if (found.has_value())
    {
        std::fprintf(out, " %zu\n", *found);
    }
    else
    {
        std::fprintf(out, " none\n");
    }

    std::vector<int> sorted_copy(input);
    sort(Span<int>(sorted_copy.data(), sorted_copy.size()));
    std::fprintf(out, "algo_sort %zu", input.size());
    for (int element : input)
    {
        std::fprintf(out, " %d", element);
    }
    std::fprintf(out, " %zu", sorted_copy.size());
    for (int element : sorted_copy)
    {
        std::fprintf(out, " %d", element);
    }
    std::fprintf(out, "\n");
}

void emit_algo_all(FILE* out)
{
    // Ordered, reverse ordered, all-equal, duplicated, and the empty and singleton ranges -- the
    // shapes the header names, and every one of them searched for a present, absent and
    // out-of-range value.
    for (int value = 0; value <= 9; ++value)
    {
        emit_algo(out, {}, value);
        emit_algo(out, {5}, value);
        emit_algo(out, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}, value);
        emit_algo(out, {9, 8, 7, 6, 5, 4, 3, 2, 1, 0}, value);
        emit_algo(out, {4, 4, 4, 4, 4, 4, 4, 4}, value);
        emit_algo(out, {7, 1, 7, 1, 7, 9, 0, 3}, value);
        emit_algo(out, {2, 0}, value);
        emit_algo(out, {3, 1, 2}, value);
    }
}

// --- Mempool -------------------------------------------------------------

/// A backing that hands out slots of a fixed array, last in first out, and counts what it holds:
/// the shape `MempoolBacking` asks for, so the Mempool can be driven without a page source.
struct CountingBacking
{
    explicit CountingBacking(u32** items, usize count) noexcept : m_items(items), m_count(count)
    {
    }

    [[nodiscard]] auto try_acquire() noexcept -> u32*
    {
        if (m_count == 0)
        {
            return nullptr;
        }
        --m_count;
        return m_items[m_count];
    }

    auto release(u32* item) noexcept -> void
    {
        m_items[m_count] = item;
        ++m_count;
    }

    [[nodiscard]] auto remaining() const noexcept -> usize
    {
        return m_count;
    }

    u32** m_items;
    usize m_count;
};

using pool_type = Mempool<u32, CountingBacking>;

/// Drives one pool through a fixed script and prints what each operation returned and what the
/// backing was left holding. The model replays the same script in file order.
void emit_mempool_script(FILE* out, usize backing_size)
{
    std::vector<u32> objects(backing_size == 0 ? 1 : backing_size);
    std::vector<u32*> slots(backing_size == 0 ? 1 : backing_size);
    for (usize index = 0; index < backing_size; ++index)
    {
        slots[index] = &objects[index];
    }
    CountingBacking backing(slots.data(), backing_size);
    pool_type pool(backing);
    std::fprintf(out, "mempool_reset %zu\n", backing_size);

    std::vector<u32*> held;
    u32* bulk[pool_type::k_bulk] = {};

    auto const take = [&]() -> void
    {
        auto const got = pool.get(Span<u32*>(bulk, pool_type::k_bulk));
        if (got.has_value())
        {
            for (usize index = 0; index < *got; ++index)
            {
                held.push_back(bulk[index]);
            }
            std::fprintf(out, "mempool_get %zu %zu\n", *got, backing.remaining());
        }
        else
        {
            std::fprintf(out, "mempool_get exhausted %zu\n", backing.remaining());
        }
    };

    auto const give = [&](usize want) -> void
    {
        usize const want_capped = want < pool_type::k_bulk ? want : pool_type::k_bulk;
        usize const count        = want_capped < held.size() ? want_capped : held.size();
        pool.put(Span<u32* const>(held.data(), count));
        held.erase(held.begin(), held.begin() + static_cast<std::ptrdiff_t>(count));
        std::fprintf(out, "mempool_put %zu %zu\n", count, backing.remaining());
    };

    // A refill, a bulk out of the cache, a partial return, a return that forces a flush, and the
    // drain: the five branches the header's `get`/`put` can take, in an order that reaches each.
    take();
    take();
    give(22);
    take();
    give(32);
    give(33);
    take();
    give(64);
    take();
    take();
    take();
}

void emit_mempool_all(FILE* out)
{
    for (usize backing_size : {usize{0}, usize{1}, usize{31}, usize{32}, usize{33}, usize{64},
                               usize{65}, usize{100}, usize{200}})
    {
        emit_mempool_script(out, backing_size);
    }
}

// --- descriptor ring ------------------------------------------------------

/// Drives one ring through a fixed script, printing every answer and the counters after each
/// burst. The model replays the same script in file order.
void emit_descriptor_script(FILE* out, usize capacity)
{
    using dreadstd::DescriptorRing;

    std::vector<u64> storage(capacity);
    DescriptorRing<u64> ring(Span<u64>(storage.data(), capacity));
    std::fprintf(out, "desc_reset %zu\n", capacity);

    usize staged  = 0;
    usize filled  = 0;

    auto const state = [&]() -> void
    {
        std::fprintf(out, "desc_state %zu %zu %d %d\n", ring.filled(), ring.vacant(),
                     ring.empty() ? 1 : 0, ring.full() ? 1 : 0);
    };

    auto const acquire = [&]() -> void
    {
        u64* const slot = ring.acquire();
        if (slot == nullptr)
        {
            std::fprintf(out, "desc_acquire full\n");
            return;
        }
        ++staged;
        std::fprintf(out, "desc_acquire %zu\n",
                     static_cast<usize>(slot - storage.data()));
    };

    auto const publish = [&]() -> void
    {
        std::fprintf(out, "desc_publish %zu\n", staged);
        ring.publish(staged);
        filled += staged;
        staged = 0;
    };

    auto const ready = [&]() -> void
    {
        u64* const slot = ring.ready();
        if (slot == nullptr)
        {
            std::fprintf(out, "desc_ready none\n");
            return;
        }
        std::fprintf(out, "desc_ready %zu\n", static_cast<usize>(slot - storage.data()));
    };

    auto const consume = [&](usize want) -> void
    {
        usize const count = want < filled ? want : filled;
        std::fprintf(out, "desc_consume %zu\n", count);
        ring.consume(count);
        filled -= count;
        state();
    };

    state();
    acquire();
    acquire();
    ready();
    publish();
    state();
    ready();
    consume(1);
    acquire();
    acquire();
    acquire();
    publish();
    ready();
    consume(2);
    acquire();
    publish();
    ready();
    consume(capacity + 4);
}

void emit_descriptor_all(FILE* out)
{
    for (usize capacity : {usize{1}, usize{2}, usize{4}, usize{8}, usize{16}})
    {
        emit_descriptor_script(out, capacity);
    }
}

// --- large pages ----------------------------------------------------------

constexpr u16 LP_NODE         = 0;
constexpr u16 LP_OTHER_NODE   = 1;
constexpr usize LP_ARENA      = 8 * 1024 * 1024;

/// A large-page source over a fixed arena of 2 MiB frames, with a switch for a source that
/// reports the wrong placement -- the one thing a source can do that the header traps on.
struct LpSource
{
    u8* arena     = nullptr;
    usize used    = 0;
    bool lie      = false;

    [[nodiscard]] auto alloc_pages(usize count, PageSize size, NodeId node) noexcept
        -> Result<PhysAddr, PageError>
    {
        if (count == 0)
        {
            return Result<PhysAddr, PageError>::err(
                PageError::InvalidCount);
        }
        if (node.value != LP_NODE || size != PageSize::Huge2m)
        {
            return Result<PhysAddr, PageError>::err(
                PageError::OutOfMemory);
        }
        usize const need = count * page_bytes(size);
        if (need > LP_ARENA - used)
        {
            return Result<PhysAddr, PageError>::err(
                PageError::OutOfMemory);
        }
        usize const start = used;
        used += need;
        return Result<PhysAddr, PageError>::ok(
            PhysAddr::from_u64(reinterpret_cast<u64>(arena + start)));
    }

    auto free_pages(PhysAddr, usize, PageSize) noexcept -> void
    {
    }

    [[nodiscard]] auto node_of(PhysAddr) noexcept -> NodeId
    {
        return NodeId{lie ? LP_OTHER_NODE : LP_NODE};
    }

    [[nodiscard]] auto page_size_of(PhysAddr) noexcept -> PageSize
    {
        return lie ? PageSize::Base4k : PageSize::Huge2m;
    }
};

/// The arena the pool vectors run over. Static, because megabytes of stack in a generator is a
/// stack overflow waiting for the first person to run it under a small `ulimit`.
u8 lp_arena[LP_ARENA] = {};

constexpr unsigned size_index(PageSize size)
{
    switch (size)
    {
    case PageSize::Base4k:
        return 0;
    case PageSize::Huge2m:
        return 1;
    case PageSize::Huge1g:
        return 2;
    }
    return 0;
}

using lp_run_type =
    NodeRun<LpSource, NodeId{LP_NODE}, PageSize::Huge2m>;

/// Builds a pool of `N` slots over a run the source proved was this node and this size, then
/// drains it and releases everything back. The emit order is the model's replay order.
template<usize N> void emit_lp_pool(FILE* out, lp_run_type const& run)
{
    using dreadstd::NodeSlot;

    using slot_type = NodeSlot<u32, NodeId{LP_NODE}, PageSize::Huge2m>;
    constexpr unsigned node = static_cast<unsigned>(slot_type::node().value);
    constexpr unsigned size = size_index(slot_type::page_size());

    std::fprintf(out, "lp_pool %u %u %zu %zu ok\n", node, size, N, N * sizeof(u32));
    NodePool<u32, N, NodeId{LP_NODE}, PageSize::Huge2m> pool{run};
    std::fprintf(out, "lp_pool_free %u %u %zu %zu\n", node, size, N, pool.free_count());

    slot_type slots[N];
    for (usize index = 0; index < N; ++index)
    {
        usize const before = pool.free_count();
        slots[index]       = pool.try_acquire();
        std::fprintf(out, "lp_pool_acquire %u %u %zu %s %zu\n", node, size, before,
                     static_cast<bool>(slots[index]) ? "ok" : "empty", pool.free_count());
        std::fprintf(out, "lp_slot_tag %u %u\n", static_cast<unsigned>(slot_type::node().value),
                     size_index(slot_type::page_size()));
    }
    auto const exhausted = pool.acquire();
    std::fprintf(out, "lp_pool_acquire %u %u %zu %s %zu\n", node, size, pool.free_count(),
                 exhausted.has_value() ? "ok" : "empty", pool.free_count());
    for (usize index = 0; index < N; ++index)
    {
        usize const before = pool.free_count();
        pool.release(slots[index]);
        std::fprintf(out, "lp_pool_release %u %u %zu %zu\n", node, size, before,
                     pool.free_count());
    }
}

void emit_lp_pools(FILE* out)
{
    LpSource source{lp_arena, 0, false};
    auto const run = alloc_node_run<NodeId{LP_NODE}, PageSize::Huge2m>(source, 1);
    if (!run.has_value())
    {
        return;
    }
    emit_lp_pool<4>(out, *run);
    emit_lp_pool<8>(out, *run);
    emit_lp_pool<16>(out, *run);
}

void emit_large_pages(FILE* out)
{
    using dreadstd::same_node;

    for (PageSize size :
         {PageSize::Base4k, PageSize::Huge2m, PageSize::Huge1g})
    {
        std::fprintf(out, "lp_page_bytes %u %zu\n", size_index(size), page_bytes(size));
    }

    for (u16 left : {u16{0}, u16{1}, u16{65535}})
    {
        for (u16 right : {u16{0}, u16{1}, u16{65535}})
        {
            std::fprintf(out, "lp_same_node %u %u %d\n", left, right,
                         same_node(NodeId{left}, NodeId{right}) ? 1 : 0);
        }
    }

    // An unminted run: what a caller can build, and what no pool can be built from.
    {
        lp_run_type const unproven{};
        std::fprintf(out, "lp_run %u %zu %zu %d\n", size_index(PageSize::Huge2m),
                     unproven.pages(), unproven.bytes(), unproven.empty() ? 1 : 0);
    }

    // Runs: an honest source for three page counts, and an exhausted one for the `err` arm.
    for (usize pages : {usize{1}, usize{2}, usize{4}})
    {
        LpSource source{lp_arena, 0, false};
        auto const run =
            alloc_node_run<NodeId{LP_NODE}, PageSize::Huge2m>(source, pages);
        if (run.has_value())
        {
            // The offset of the run inside the arena, not the host pointer: the model has no
            // address space, and the offset is what a source that bumped a cursor reports.
            usize const offset =
                static_cast<usize>(run->address().to_u64() - reinterpret_cast<u64>(lp_arena));
            std::fprintf(out, "lp_alloc %u %u %zu ok %zu\n", LP_NODE, 1u, pages, offset);
            std::fprintf(out, "lp_run %u %zu %zu %d\n", size_index(run->page_size()),
                         run->pages(), run->bytes(), run->empty() ? 1 : 0);
        }
        else
        {
            std::fprintf(out, "lp_alloc %u %u %zu err\n", LP_NODE, 1u, pages);
        }
    }
    // An exhausted source is deliberately *not* emitted: whether a source has the frames is the
    // source's own state, which the model does not model, so a vector for the `err` arm would be a
    // line no checker could refute.

    // A source that reports another node and another size: the header's `contract_violation`, so
    // the vector is the fork's answer to "did the child die by a signal".
    {
        LpSource liar{lp_arena, 0, true};
        bool const trapped = dreadstd_test::dies_by_signal(
            [&liar]() -> void
            { (void)alloc_node_run<NodeId{LP_NODE}, PageSize::Huge2m>(liar, 1); });
        std::fprintf(out, "lp_lie %u %u 1 %d\n", LP_NODE, 1u, trapped ? 1 : 0);
    }

    emit_lp_pools(out);

    // A pool built from a run too short for its slots, and from an unminted run: both trap.
    {
        LpSource source{lp_arena, 0, false};
        auto const run =
            alloc_node_run<NodeId{LP_NODE}, PageSize::Huge2m>(source, 1);
        bool const trapped = dreadstd_test::dies_by_signal(
            [&run]() -> void
            {
                NodePool<u32, 1u << 20, NodeId{LP_NODE}, PageSize::Huge2m>
                    pool{*run};
                (void)pool.free_count();
            });
        std::fprintf(out, "lp_pool_short %u %u 1 %zu %d\n", LP_NODE, 1u,
                     (usize{1} << 20) * sizeof(u32), trapped ? 1 : 0);
    }
    {
        bool const trapped = dreadstd_test::dies_by_signal(
            []() -> void
            {
                lp_run_type const unproven{};
                NodePool<u32, 8, NodeId{LP_NODE}, PageSize::Huge2m> const
                    pool{unproven};
                (void)pool.free_count();
            });
        std::fprintf(out, "lp_pool_unminted %d\n", trapped ? 1 : 0);
    }
}
}  // namespace

int main()
{
    FILE* const out = stdout;
    emit_all_fields<u8>(out);
    emit_all_fields<u16>(out);
    emit_all_fields<u32>(out);
    emit_all_fields<u64>(out);

    emit_flags<Perm8>(out, 64);
    emit_flags<Perm16>(out, 64);
    emit_flags<Perm32>(out, 64);
    emit_flags<Perm64>(out, 64);

    emit_ring(out);
    emit_stat_all(out);

    emit_algo_all(out);
    emit_mempool_all(out);
    emit_descriptor_all(out);
    emit_large_pages(out);
    return 0;
}
