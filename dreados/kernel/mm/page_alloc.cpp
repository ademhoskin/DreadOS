// The LLFREE-lower frame allocator: bitfields, no lock, CAS alloc/free.

#include "kernel/mm/page_alloc.hpp"

#include "dreadstd/core/byte_cast.hpp"
#include "dreadstd/core/layout.hpp"
#include "dreadstd/core/math.hpp"
#include "dreadstd/core/narrow.hpp"
#include "dreadstd/core/widths.hpp"

namespace
{
using dreadstd::core::Array;
using dreadstd::sync::Atomic;
using dreados::mm::ChunkBits;
using dreados::mm::ChunkEntry;
using dreadstd::core::min;
using dreadstd::core::narrow_cast;
using dreadstd::core::u16;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreadstd::core::Unit;
using dreadstd::core::usize;

constexpr u64 K_FRAMES_PER_CHUNK{512};
constexpr u64 K_REGION_BYTES{1024UL * 1024 * 1024};
constexpr u64 K_MAX_RUN{64};
constexpr u32 K_FREE_MASK{0x3FF}; // bits 0..9: free frames or fully-free chunks
constexpr u32 K_HUGE_BIT{1U << 10U}; // bit 10: the span is out as one huge page
constexpr u32 K_FULL_FREE{512};      // the count field's full value

/// Writes zeros over `bytes` bytes at `base`.
///
/// A plain loop: the freestanding build has no libc, and the compiler lowers
/// the fixed-shape loop to `memset`, which the kernel defines.
auto zero_bytes(u8* base, u64 bytes) noexcept -> Unit
{
    for (u64 index{u64{0}}; index < bytes; ++index)
    {
        base[index] = u8{0};
    }
    return Unit{};
}

/// The bits of frames `first` through `first + count` that live in `word`.
[[nodiscard]] auto word_mask(u64 first, u64 end, u64 word) noexcept -> u64
{
    using dreadstd::core::max;

    u64 const lo{max(first, word * 64)};
    u64 const hi{min(end, (word * 64) + 64)};
    u64 const diff{hi - lo};
    return diff == 64 ? ~u64{0} : ((u64{1} << diff) - 1) << (lo - (word * 64));
}

/// Sets `count` bits starting at `first`, without the in-use check.
///
/// Idempotent: used by `init` and to give back the words of a run a race
/// partly took, where another thread may have set some of the bits already.
auto set_bits(ChunkBits& chunk, u64 first, u64 count) noexcept -> Unit
{
    u64 const end{first + count};
    for (usize word{first / 64}; word * 64 < end; ++word)
    {
        u64 const mask{word_mask(first, end, word)};
        u64 old{chunk.m_word.at(word).load_relaxed()};
        while ((old & mask) != mask)
        {
            if (chunk.m_word.at(word).compare_exchange_acq_rel(old, old | mask))
            {
                break;
            }
        }
    }
    return Unit{};
}

/// Marks `count` frames starting at `first` in one chunk's bitmap free.
///
/// Traps when any of them is already set: a free of a frame the allocator
/// believes is in use means the caller freed it twice or never held it.
auto mark_free(ChunkBits& chunk, u16 first, u16 count) noexcept -> Unit
{
    using dreadstd::core::contract_violation;

    u64 const begin{first};
    u64 const end{begin + count};
    if (count == 0 || end > K_FRAMES_PER_CHUNK)
    {
        contract_violation();
    }

    for (usize word{begin / 64}; word * 64 < end; ++word)
    {
        u64 const mask{word_mask(begin, end, word)};
        u64 old{chunk.m_word.at(word).load_relaxed()};
        for (;;)
        {
            if ((old & mask) != 0)
            {
                contract_violation();
            }
            if (chunk.m_word.at(word).compare_exchange_acq_rel(old, old | mask))
            {
                break;
            }
        }
    }
    return Unit{};
}

/// @return whether frames `first` through `first + count` are all free in
/// `snapshot`
[[nodiscard]] auto
run_free(Array<u64, 8> const& snapshot, u64 first, u64 count) noexcept -> bool
{
    u64 const end{first + count};
    for (usize word{first / 64}; word * 64 < end; ++word)
    {
        if ((snapshot[word] & word_mask(first, end, word)) !=
            word_mask(first, end, word))
        {
            return false;
        }
    }
    return true;
}

/// Clears `count` bits starting at `first` via CAS, word by word.
///
/// On a lost race the words this attempt already cleared are given back, never
/// the whole run.
///
/// @return false when a race took bits this attempt still needed
auto claim_run_words(ChunkBits& chunk, u64 first, u64 count) noexcept -> bool
{
    u64 const end{first + count};
    for (usize word{first / 64}; word <= (end - 1) / 64; ++word)
    {
        u64 const mask{word_mask(first, end, word)};
        u64 old{chunk.m_word.at(word).load_relaxed()};
        for (;;)
        {
            if ((old & mask) != mask)
            {
                if (word > (first / 64))
                {
                    set_bits(chunk, first, min(end, word * 64) - first);
                }
                return false;
            }
            if (chunk.m_word.at(word).compare_exchange_acq_rel(old,
                                                               old & ~mask))
            {
                break;
            }
        }
    }
    return true;
}

/// Takes `count` contiguous free frames from one chunk, first fit.
///
/// On success the bits are cleared and `out_first` holds the first frame. The
/// run spans at most two words because `count` is at most 64.
///
/// @return false when no run is free or a racing thread took part of it
auto try_take_run(ChunkBits& chunk, u64 count, u64& out_first) noexcept -> bool
{
    Array<u64, 8> snapshot{};
    for (usize word{usize{0}}; word < 8; ++word)
    {
        snapshot[word] = chunk.m_word.at(word).load_relaxed();
    }

    u64 first{0};
    while (first + count <= K_FRAMES_PER_CHUNK)
    {
        if (!run_free(snapshot, first, count))
        {
            ++first;
            continue;
        }
        if (claim_run_words(chunk, first, count))
        {
            out_first = first;
            return true;
        }
        u64 const end{first + count};
        for (usize word{first / 64}; word <= (end - 1) / 64; ++word)
        {
            snapshot[word] = chunk.m_word.at(word).load_relaxed();
        }
        ++first;
    }
    return false;
}

/// Adds `delta` to a region's fully-free chunk count.
///
/// The count field is modular: an update whose paired chunk update is still in
/// flight can read a count one off the truth, and the field then wraps within
/// its ten bits instead of smearing into the flag. The paired update or this
/// update's own compensation brings the field back, and at rest the field is
/// exact. The one early return is a region held as one Huge1g page: no chunk
/// inside it can legitimately change the count, and its Huge1g free rewrites
/// the count wholesale, so an update dropped during a takeover is fine.
auto region_add(Atomic<u32>& region, u32 delta) noexcept -> Unit
{
    u32 state{region.load_relaxed()};
    for (;;)
    {
        if ((state & K_HUGE_BIT) != u32{0})
        {
            return Unit{};
        }
        u32 const next{(state & K_HUGE_BIT) | ((state + delta) & K_FREE_MASK)};
        if (region.compare_exchange_acq_rel(state, next))
        {
            return Unit{};
        }
    }
}

/// Swaps one fully-free chunk's state word to the huge flag with one CAS.
///
/// @return false when the chunk is not fully free or a race won the CAS
auto claim_chunk_as_huge(ChunkEntry& entry) noexcept -> bool
{
    u32 state{entry.m_state.load_relaxed()};
    for (;;)
    {
        if ((state & K_FREE_MASK) != K_FULL_FREE ||
            (state & K_HUGE_BIT) != u32{0})
        {
            return false;
        }
        if (entry.m_state.compare_exchange_acq_rel(state, K_HUGE_BIT))
        {
            return true;
        }
    }
}
} // namespace

namespace dreados::mm
{
using dreadstd::core::contract_violation;
using dreadstd::core::min;
using dreadstd::core::narrow_cast;
using dreadstd::mm::NodeId;
using dreadstd::mm::PAGE_SIZE;
using dreadstd::mm::PageError;
using dreadstd::mm::PageSize;
using dreadstd::mm::PhysAddr;
using dreadstd::core::Result;
using dreadstd::core::Span;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreadstd::core::Unit;
using dreadstd::core::usize;

auto FrameAllocator::metadata_for(Span<UsableRange const> map) noexcept
    -> Metadata
{
    using dreadstd::core::CACHE_LINE;
    using dreadstd::core::u64;

    u64 const top{
        map.empty() ? u64{0}
                    : map.data()[map.size() - 1].start.to_u64() +
                          map.data()[map.size() - 1].bytes,
    };
    u64 const chunk_count{(top + (K_CHUNK - 1)) / K_CHUNK};
    u64 const region_count{
        (chunk_count + (K_CHUNKS_PER_REGION - 1)) / K_CHUNKS_PER_REGION,
    };
    usize const raw{
        (chunk_count * sizeof(ChunkBits)) + (chunk_count * sizeof(ChunkEntry)) +
            (region_count * sizeof(RegionEntry)),
    };
    usize const bytes{(raw + (CACHE_LINE - 1)) & ~usize{CACHE_LINE - 1}};
    return Metadata{
        .bytes = bytes,
        .chunk_count = chunk_count,
        .region_count = region_count,
    };
}

auto FrameAllocator::tables(void* carve_base, Metadata const& meta) noexcept
    -> Tables
{
    using dreadstd::core::bit_cast;
    using dreadstd::core::from_address;

    usize const base{bit_cast<usize>(carve_base)};
    usize const entries_address{base + (meta.chunk_count * sizeof(ChunkBits))};
    usize const regions_address{
        entries_address + (meta.chunk_count * sizeof(ChunkEntry)),
    };
    return Tables{
        .bits = from_address<ChunkBits>(base),
        .entries = from_address<ChunkEntry>(entries_address),
        .regions = from_address<RegionEntry>(regions_address),
        .chunk_count = meta.chunk_count,
        .region_count = meta.region_count,
    };
}

auto FrameAllocator::fill_tables(PhysAddr carve_base,
                                 Span<UsableRange const> map,
                                 u8* hhdm_base) noexcept -> Tables
{
    Metadata const meta{metadata_for(map)};
    u8* const carve{hhdm_base + carve_base.to_u64()};
    Tables const t{tables(carve, meta)};

    zero_bytes(carve,
               (t.chunk_count * sizeof(ChunkBits)) +
                   (t.chunk_count * sizeof(ChunkEntry)) +
                   (t.region_count * sizeof(RegionEntry)));

    for (usize span{usize{0}}; span < map.size(); ++span)
    {
        UsableRange const& range{map.data()[span]};
        if (range.bytes == usize{0})
        {
            continue;
        }
        u64 const start{range.start.to_u64()};
        u64 const end{start + range.bytes};
        u64 const first_chunk{start / K_CHUNK};
        u64 const last_chunk{(end - 1) / K_CHUNK};
        for (u64 chunk{first_chunk}; chunk <= last_chunk; ++chunk)
        {
            u64 const chunk_start{chunk * K_CHUNK};
            u64 const lo{
                start > chunk_start ? (start - chunk_start) / PAGE_SIZE
                                    : u64{0},
            };
            u64 const hi{
                end < (chunk_start + K_CHUNK) ? (end - chunk_start) / PAGE_SIZE
                                              : K_FRAMES_PER_CHUNK,
            };
            if (hi <= lo)
            {
                continue;
            }
            set_bits(t.bits[chunk], lo, hi - lo);
            t.entries[chunk].m_state.fetch_add_acq_rel(
                narrow_cast<u32>(hi - lo));
        }
    }

    for (u64 chunk{u64{0}}; chunk < t.chunk_count; ++chunk)
    {
        if ((t.entries[chunk].m_state.load_relaxed() & K_FREE_MASK) ==
            K_FULL_FREE)
        {
            t.regions[chunk / K_CHUNKS_PER_REGION].m_state.fetch_add_acq_rel(
                u32{1});
        }
    }

    return t;
}

auto FrameAllocator::init(PhysAddr carve_base,
                          Span<UsableRange const> map,
                          u8* hhdm_base) noexcept -> FrameAllocator
{
    return {fill_tables(carve_base, map, hhdm_base), hhdm_base};
}

auto FrameAllocator::attach(PhysAddr carve_base,
                            Span<UsableRange const> map,
                            u8* hhdm_base) noexcept -> Unit
{
    Tables const t{fill_tables(carve_base, map, hhdm_base)};
    m_bits = t.bits;
    m_entries = t.entries;
    m_regions = t.regions;
    m_chunk_count = t.chunk_count;
    m_region_count = t.region_count;
    m_hhdm_base = hhdm_base;
    m_hint.value.store_relaxed(u64{0});
    return Unit{};
}

FrameAllocator::FrameAllocator(Tables tables, u8* hhdm_base) noexcept
    : m_bits{tables.bits}
    , m_entries{tables.entries}
    , m_regions{tables.regions}
    , m_chunk_count{tables.chunk_count}
    , m_region_count{tables.region_count}
    , m_hhdm_base{hhdm_base}
{
}

auto FrameAllocator::alloc_pages(usize count) noexcept
    -> Result<PhysAddr, PageError>
{
    if (count == usize{0} || count > K_MAX_RUN)
    {
        return Result<PhysAddr, PageError>::err(PageError::InvalidCount);
    }
    u32 const want{narrow_cast<u32>(count)};

    for (u64 step{u64{0}}; step < m_chunk_count; ++step)
    {
        u64 const chunk{(m_hint.value.load_relaxed() + step) % m_chunk_count};
        ChunkEntry& entry{m_entries[chunk]};

        u32 const seen{entry.m_state.load_relaxed()};
        if ((seen & K_HUGE_BIT) != u32{0} || (seen & K_FREE_MASK) < want)
        {
            continue;
        }

        u64 first{0};
        if (!try_take_run(m_bits[chunk], count, first))
        {
            continue;
        }

        // The huge owner never touches the bitmap, so a lost race only needs
        // the run given back; the bits are restored, never abandoned. The
        // region count is updated before the chunk word and rolled back if
        // the chunk word moves, so the pair never hangs on another thread.
        u32 state{entry.m_state.load_relaxed()};
        bool taken{false};
        for (;;)
        {
            if ((state & K_HUGE_BIT) != u32{0} || (state & K_FREE_MASK) < want)
            {
                set_bits(m_bits[chunk], first, count);
                break;
            }
            bool const was_full{(state & K_FREE_MASK) == K_FULL_FREE};
            if (was_full)
            {
                region_add(m_regions[chunk / K_CHUNKS_PER_REGION].m_state,
                           -u32{1});
            }
            if (entry.m_state.compare_exchange_acq_rel(state, state - want))
            {
                taken = true;
                break;
            }
            if (was_full)
            {
                region_add(m_regions[chunk / K_CHUNKS_PER_REGION].m_state,
                           u32{1});
            }
        }
        if (!taken)
        {
            continue;
        }

        m_hint.value.store_relaxed(chunk);
        u64 const address{(chunk * K_CHUNK) + (first * PAGE_SIZE)};
        zero_bytes(m_hhdm_base + address, count * PAGE_SIZE);
        return Result<PhysAddr, PageError>::ok(PhysAddr::from_u64(address));
    }
    return Result<PhysAddr, PageError>::err(PageError::OutOfMemory);
}

auto FrameAllocator::free_pages(PhysAddr address, usize count) noexcept -> Unit
{
    u64 const addr{address.to_u64()};
    u64 const chunk{addr / K_CHUNK};
    if (chunk >= m_chunk_count || (addr % PAGE_SIZE) != u64{0})
    {
        contract_violation();
    }
    u64 const frame{(addr % K_CHUNK) / PAGE_SIZE};
    if (count == usize{0} || count > K_FRAMES_PER_CHUNK ||
        (frame + count) > K_FRAMES_PER_CHUNK)
    {
        contract_violation();
    }
    ChunkEntry& entry{m_entries[chunk]};

    // Huge check and the bitmap first: the count never moves without its bits,
    // and a free into a held huge page traps before touching anything.
    u32 state{entry.m_state.load_relaxed()};
    if ((state & K_HUGE_BIT) != u32{0})
    {
        contract_violation();
    }

    zero_bytes(m_hhdm_base + addr, count * PAGE_SIZE);
    // Traps on an already-set bit: a double free or a run this allocator never
    // handed out.
    mark_free(m_bits[chunk], narrow_cast<u16>(frame), narrow_cast<u16>(count));

    // The region count is updated before the chunk word and rolled back if
    // the chunk word moves, mirroring the alloc path.
    for (;;)
    {
        bool const crosses{(state & K_FREE_MASK) + count == K_FULL_FREE};
        if (crosses)
        {
            region_add(m_regions[chunk / K_CHUNKS_PER_REGION].m_state, u32{1});
        }
        if (entry.m_state.compare_exchange_acq_rel(
                state, state + narrow_cast<u32>(count)))
        {
            break;
        }
        if (crosses)
        {
            region_add(m_regions[chunk / K_CHUNKS_PER_REGION].m_state, -u32{1});
        }
    }
    return Unit{};
}

auto FrameAllocator::alloc_pages(usize count,
                                 PageSize size,
                                 NodeId node) noexcept
    -> Result<PhysAddr, PageError>
{
    (void)node;

    if (size == PageSize::Base4k)
    {
        return alloc_pages(count);
    }
    if (count != usize{1})
    {
        return Result<PhysAddr, PageError>::err(PageError::InvalidCount);
    }

    u64 address{0};
    if (size == PageSize::Huge2m)
    {
        if (!claim_chunk_huge(address))
        {
            return Result<PhysAddr, PageError>::err(PageError::OutOfMemory);
        }
        zero_bytes(m_hhdm_base + address, K_CHUNK);
        return Result<PhysAddr, PageError>::ok(PhysAddr::from_u64(address));
    }
    if (size == PageSize::Huge1g)
    {
        if (!claim_region_huge(address))
        {
            return Result<PhysAddr, PageError>::err(PageError::OutOfMemory);
        }
        zero_bytes(m_hhdm_base + address, K_REGION_BYTES);
        return Result<PhysAddr, PageError>::ok(PhysAddr::from_u64(address));
    }
    return Result<PhysAddr, PageError>::err(PageError::InvalidCount);
}

/// Claims one fully-free chunk as a single Huge2m page, scanning from `m_hint`.
///
/// The swap from a full chunk to the huge flag is one CAS, so the loser of a
/// race simply moves on; a held chunk's bitmap is left untouched and stays
/// all-set.
///
/// @return false when no chunk is fully free
auto FrameAllocator::claim_chunk_huge(u64& out_address) noexcept -> bool
{
    for (u64 step{u64{0}}; step < m_chunk_count; ++step)
    {
        u64 const chunk{(m_hint.value.load_relaxed() + step) % m_chunk_count};
        if (!claim_chunk_as_huge(m_entries[chunk]))
        {
            continue;
        }

        region_add(m_regions[chunk / K_CHUNKS_PER_REGION].m_state, -u32{1});

        m_hint.value.store_relaxed(chunk);
        out_address = chunk * K_CHUNK;
        return true;
    }
    return false;
}

/// Rolls the chunks a lost Huge1g race claimed back to fully-free.
auto FrameAllocator::roll_back_claimed_chunks(u64 first_chunk,
                                              u64 claimed) noexcept -> Unit
{
    for (u64 chunk{first_chunk}; chunk < first_chunk + claimed; ++chunk)
    {
        u32 state{m_entries[chunk].m_state.load_relaxed()};
        while ((state & K_HUGE_BIT) != u32{0})
        {
            if (m_entries[chunk].m_state.compare_exchange_acq_rel(state,
                                                                  K_FULL_FREE))
            {
                break;
            }
        }
    }
    return Unit{};
}

/// Claims every chunk of one region, then the region word itself, as one
/// Huge1g page.
///
/// Chunks are claimed first and the region word last, so the region count is
/// never modified on a losing path: a failed claim rolls only its own chunks
/// back.
///
/// @return false when no region is fully free
auto FrameAllocator::claim_region_huge(u64& out_address) noexcept -> bool
{
    for (u64 region{u64{0}}; region < m_region_count; ++region)
    {
        RegionEntry& entry{m_regions[region]};
        if ((entry.m_state.load_relaxed() & K_FREE_MASK) != K_FULL_FREE)
        {
            continue;
        }

        u64 const first_chunk{region * K_CHUNKS_PER_REGION};
        u64 const last_chunk{
            min(first_chunk + K_CHUNKS_PER_REGION, m_chunk_count),
        };
        u64 claimed{0};
        bool won{true};
        for (u64 chunk{first_chunk}; chunk < last_chunk; ++chunk)
        {
            if (!claim_chunk_as_huge(m_entries[chunk]))
            {
                won = false;
                break;
            }
            ++claimed;
        }
        if (!won)
        {
            roll_back_claimed_chunks(first_chunk, claimed);
            continue;
        }

        u32 state{entry.m_state.load_relaxed()};
        if ((state & K_FREE_MASK) != K_FULL_FREE ||
            (state & K_HUGE_BIT) != u32{0} ||
            !entry.m_state.compare_exchange_acq_rel(state, K_HUGE_BIT))
        {
            // The region word moved under us; give the claimed chunks back.
            roll_back_claimed_chunks(first_chunk, claimed);
            continue;
        }

        out_address = region * K_REGION_BYTES;
        return true;
    }
    return false;
}

auto FrameAllocator::free_pages(PhysAddr address,
                                usize count,
                                PageSize size) noexcept -> Unit
{
    using dreadstd::core::u64;

    if (size == PageSize::Base4k)
    {
        return free_pages(address, count);
    }
    if (count != usize{1})
    {
        contract_violation();
    }

    u64 const addr{address.to_u64()};
    if (size == PageSize::Huge2m)
    {
        unmap_chunk_huge(addr);
        return Unit{};
    }
    if (size == PageSize::Huge1g)
    {
        unmap_region_huge(addr);
        return Unit{};
    }

    contract_violation();
    return Unit{};
}

/// Restores every chunk of `region` from the huge flag to fully-free.
auto FrameAllocator::restore_region_chunks(u64 region) noexcept -> Unit
{
    u64 const first_chunk{region * K_CHUNKS_PER_REGION};
    u64 const last_chunk{min(first_chunk + K_CHUNKS_PER_REGION, m_chunk_count)};
    for (u64 chunk{first_chunk}; chunk < last_chunk; ++chunk)
    {
        u32 chunk_state{m_entries[chunk].m_state.load_relaxed()};
        for (;;)
        {
            if ((chunk_state & K_HUGE_BIT) == u32{0})
            {
                break;
            }
            if (m_entries[chunk].m_state.compare_exchange_acq_rel(chunk_state,
                                                                  K_FULL_FREE))
            {
                break;
            }
        }
    }
    return Unit{};
}

/// Publishes the Huge2m span at `address` back to fully-free and zeroes it.
///
/// @pre `address` is a chunk-aligned Huge2m span this allocator handed out and
/// its region is not held as one Huge1g page
auto FrameAllocator::unmap_chunk_huge(u64 addr) noexcept -> Unit
{
    u64 const chunk{addr / K_CHUNK};
    if ((addr % K_CHUNK) != u64{0} || chunk >= m_chunk_count)
    {
        contract_violation();
    }
    if ((m_regions[chunk / K_CHUNKS_PER_REGION].m_state.load_relaxed() &
         K_HUGE_BIT) != u32{0})
    {
        contract_violation();
    }
    ChunkEntry& entry{m_entries[chunk]};
    u32 state{entry.m_state.load_relaxed()};
    for (;;)
    {
        if ((state & K_HUGE_BIT) == u32{0})
        {
            contract_violation();
        }
        if (entry.m_state.compare_exchange_acq_rel(state, K_FULL_FREE))
        {
            break;
        }
    }
    region_add(m_regions[chunk / K_CHUNKS_PER_REGION].m_state, u32{1});
    zero_bytes(m_hhdm_base + addr, K_CHUNK);
    return Unit{};
}

/// Publishes the Huge1g span at `address` back to fully-free and zeroes it.
///
/// The region word is cleared first and the chunks after, so a racing base
/// allocator never sees chunks free while the region still counts them held.
///
/// @pre `address` is a region-aligned Huge1g span this allocator handed out
auto FrameAllocator::unmap_region_huge(u64 addr) noexcept -> Unit
{
    u64 const region{addr / K_REGION_BYTES};
    if ((addr % K_REGION_BYTES) != u64{0} || region >= m_region_count)
    {
        contract_violation();
    }
    RegionEntry& entry{m_regions[region]};
    u32 state{entry.m_state.load_relaxed()};
    for (;;)
    {
        if ((state & K_HUGE_BIT) == u32{0})
        {
            contract_violation();
        }
        if (entry.m_state.compare_exchange_acq_rel(state, K_FULL_FREE))
        {
            break;
        }
    }
    restore_region_chunks(region);
    zero_bytes(m_hhdm_base + addr, K_REGION_BYTES);
    return Unit{};
}

auto FrameAllocator::node_of([[maybe_unused]] PhysAddr address) noexcept
    -> NodeId
{
    return NodeId{.value = 0};
}

auto FrameAllocator::page_size_of(PhysAddr address) noexcept -> PageSize
{
    using dreadstd::core::u64;

    u64 const addr{address.to_u64()};
    u64 const region{addr / K_REGION_BYTES};
    if (region < m_region_count &&
        (m_regions[region].m_state.load_relaxed() & K_HUGE_BIT) != u32{0})
    {
        return PageSize::Huge1g;
    }
    u64 const chunk{addr / K_CHUNK};
    if (chunk < m_chunk_count &&
        (m_entries[chunk].m_state.load_relaxed() & K_HUGE_BIT) != u32{0})
    {
        // A base frame cannot exist inside a huge-held chunk, so the flag is
        // the size the whole span was handed out in.
        return PageSize::Huge2m;
    }
    return PageSize::Base4k;
}
} // namespace dreados::mm
