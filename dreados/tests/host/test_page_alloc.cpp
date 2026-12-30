// Red suite for dreados::mm::FrameAllocator -- the LLFREE-lower frame
// allocator.
//
// Derived from the class's stated contract (free_count == popcount of the chunk
// bits, a full chunk is 512 free frames, huge pages are the same trick one and
// two levels up), not from the implementation.
//
// The bitmap oracle reads the metadata tables the allocator owns. The suite
// lays out its own carve with the same public helpers `attach` uses, so the
// oracle inspects the bytes `attach` was told to initialise rather than
// whatever the allocator keeps private.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "death.hpp"
#include "kernel/mm/page_alloc.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <dreadstd/core/align.hpp>
#include <dreadstd/core/byte_cast.hpp>
#include <dreadstd/core/layout.hpp>
#include <iostream>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{
using dreadstd::core::CACHE_LINE;
using dreados::mm::ChunkBits;
using dreados::mm::ChunkEntry;
using dreadstd_test::dies_by_signal;
using dreados::mm::FrameAllocator;
using dreadstd::mm::LargePageSource;
using dreados::mm::Metadata;
using dreadstd::mm::NodeId;
using dreadstd::mm::PAGE_SIZE;
using dreadstd::mm::PageError;
using dreadstd::mm::PageSize;
using dreadstd::mm::PageSource;
using dreadstd::mm::PhysAddr;
using dreados::mm::RegionEntry;
using dreadstd::core::Span;
using dreados::mm::Tables;
using dreadstd::core::u16;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreadstd::core::Unit;
using dreados::mm::UsableRange;
using dreadstd::core::usize;

constexpr u64 K_FRAME{PAGE_SIZE};
constexpr u64 K_CHUNK{2UL * 1024 * 1024};
constexpr u64 K_REGION{1024UL * 1024 * 1024};
constexpr u64 K_FRAMES_PER_CHUNK{512};
constexpr u64 K_CHUNKS_PER_REGION{512};
constexpr u8 K_POISON{0xAA};
constexpr u8 K_ZERO{0};
/// Slack bytes added to the backing so the HHDM base can be aligned up.
constexpr usize K_ALIGN_SLACK{CACHE_LINE};

/// @return a usable span starting at `start` and `bytes` long
[[nodiscard]] auto range(u64 start, u64 bytes) -> UsableRange
{
    return UsableRange{
        .start = PhysAddr::from_u64(start),
        .bytes = static_cast<usize>(bytes),
    };
}

/// @return the highest byte any span in `map` touches
[[nodiscard]] auto highest_end(std::vector<UsableRange> const& map) -> u64
{
    u64 top{0};
    for (UsableRange const& span : map)
    {
        u64 const end{span.start.to_u64() + span.bytes};
        top = std::max(top, end);
    }
    return top;
}

/// @return `base` rounded up to a cache-line boundary
[[nodiscard]] auto align64(u8 const* base) -> u8*
{
    using dreadstd::core::align_up;
    using dreadstd::core::bit_cast;
    using dreadstd::core::from_address;
    using dreadstd::core::usize;
    auto const raw{bit_cast<usize>(base)};
    return from_address<u8>(align_up<CACHE_LINE>(raw));
}

/// One allocator over a caller-chosen map, plus the backing store that stands
/// in for the HHDM mapping.
///
/// The metadata carve sits just past the managed bytes, inside the same backing
/// block, at physical `top`. The HHDM base is cache-line aligned within the
/// backing so the carve, at `m_hhdm + m_top`, is too. The managed bytes are
/// poisoned before `attach` runs, so a frame handed out that is not zeroed
/// fails its assertion; the carve is left zeroed, which `attach` fills in.
class System
{
public:
    explicit System(std::vector<UsableRange> ranges)
        : m_map(std::move(ranges))
        , m_meta(FrameAllocator::metadata_for(
              Span<UsableRange const>(m_map.data(), m_map.size())))
        , m_top(highest_end(m_map))
        , m_backing(static_cast<usize>(m_top) + m_meta.bytes + K_ALIGN_SLACK,
                    K_ZERO)
        , m_hhdm(align64(m_backing.data()))
    {
        std::memset(m_hhdm, K_POISON, static_cast<usize>(m_top));
        m_alloc.attach(PhysAddr::from_u64(m_top),
                       Span<UsableRange const>(m_map.data(), m_map.size()),
                       m_hhdm);
    }

    /// @return the metadata tables `attach` was told to fill in
    [[nodiscard]] auto tables() -> Tables
    {
        return FrameAllocator::tables(static_cast<void*>(m_hhdm + m_top),
                                      m_meta);
    }

    /// @return the byte at physical address `address`
    [[nodiscard]] auto at(PhysAddr address) -> u8*
    {
        return m_hhdm + address.to_u64();
    }

    /// @return the byte at physical address `address`
    [[nodiscard]] auto at(u64 address) -> u8*
    {
        return m_hhdm + address;
    }

    /// @return the metadata layout the fixture computed
    [[nodiscard]] auto meta() const noexcept -> Metadata
    {
        return m_meta;
    }

    /// @return the aligned HHDM base
    [[nodiscard]] auto hhdm() noexcept -> u8*
    {
        return m_hhdm;
    }

    /// @return the metadata carve base, at `m_hhdm + m_top`
    [[nodiscard]] auto carve() noexcept -> u8*
    {
        return m_hhdm + m_top;
    }

    [[nodiscard]] auto alloc() noexcept -> FrameAllocator&
    {
        return m_alloc;
    }

private:
    std::vector<UsableRange> m_map;
    Metadata m_meta;
    u64 m_top;
    std::vector<u8> m_backing;
    u8* m_hhdm;
    FrameAllocator m_alloc{};
};

[[nodiscard]] auto map_one_chunk() -> std::vector<UsableRange>
{
    return {range(0, K_CHUNK)};
}

[[nodiscard]] auto map_two_chunks() -> std::vector<UsableRange>
{
    return {range(0, 2 * K_CHUNK)};
}

[[nodiscard]] auto map_four_chunks() -> std::vector<UsableRange>
{
    return {range(0, 4 * K_CHUNK)};
}

[[nodiscard]] auto map_one_region() -> std::vector<UsableRange>
{
    return {range(0, K_REGION)};
}

/// A 1 GiB region with one 2 MiB chunk (chunk 256) left out as an MMIO hole.
[[nodiscard]] auto map_hole_region() -> std::vector<UsableRange>
{
    return {
        range(0, K_REGION / 2),
        range((K_REGION / 2) + K_CHUNK, (K_REGION / 2) - K_CHUNK),
    };
}

/// @return whether every byte in `bytes` equals `value`
[[nodiscard]] auto all_bytes_are(Span<u8 const> bytes, u8 value) -> bool
{
    return std::ranges::all_of(bytes,
                               [value](u8 byte) { return byte == value; });
}

/// Packed state-word layout, decoding what `ChunkEntry`/`RegionEntry` hold.
constexpr u32 K_STATE_FREE_MASK{
    0x3FF,
}; ///< bits 0..9: free frames or full chunks
constexpr u32 K_STATE_HUGE_BIT{1U << 10U}; ///< bit 10: out as one huge page

/// @return the chunk's published free-frame counter
[[nodiscard]] auto chunk_free(Tables const& tables, u64 chunk) -> u16
{
    return static_cast<u16>(tables.entries[chunk].m_state.load_relaxed() &
                            K_STATE_FREE_MASK);
}

/// @return the chunk's published huge flag
[[nodiscard]] auto chunk_huge(Tables const& tables, u64 chunk) -> u16
{
    return (tables.entries[chunk].m_state.load_relaxed() & K_STATE_HUGE_BIT) !=
                   0
               ? u16{1}
               : u16{0};
}

/// @return the region's published fully-free chunk count
[[nodiscard]] auto region_full(Tables const& tables, u64 region) -> u16
{
    return static_cast<u16>(tables.regions[region].m_state.load_relaxed() &
                            K_STATE_FREE_MASK);
}

/// @return the region's published huge flag
[[nodiscard]] auto region_huge(Tables const& tables, u64 region) -> u16
{
    return (tables.regions[region].m_state.load_relaxed() & K_STATE_HUGE_BIT) !=
                   0
               ? u16{1}
               : u16{0};
}

/// Checks the two stated invariants against the tables: every chunk's counter
/// equals the popcount of its bits, and every region's `full_chunks` equals the
/// number of its chunks with 512 free frames.
///
/// @return one line per mismatch, empty when the tables agree with themselves
[[nodiscard]] auto oracle_violations(Tables const& tables)
    -> std::vector<std::string>
{
    std::vector<std::string> found;
    for (u64 chunk{0}; chunk < tables.chunk_count; ++chunk)
    {
        u16 const free{chunk_free(tables, chunk)};
        u64 popcount{0};
        for (usize word{0}; word < 8; ++word)
        {
            popcount += static_cast<u64>(std::popcount(
                tables.bits[chunk].m_word.at(word).load_relaxed()));
        }
        if (chunk_huge(tables, chunk) != 0)
        {
            if (free != 0)
            {
                found.push_back("chunk " + std::to_string(chunk) +
                                ": huge with free counter " +
                                std::to_string(free));
            }
        }
        else if (static_cast<u64>(free) != popcount)
        {
            found.push_back("chunk " + std::to_string(chunk) + ": free_count " +
                            std::to_string(free) + " != popcount " +
                            std::to_string(popcount));
        }
        if (static_cast<u64>(free) > K_FRAMES_PER_CHUNK)
        {
            found.push_back("chunk " + std::to_string(chunk) + ": free_count " +
                            std::to_string(free) + " above 512");
        }
    }
    for (u64 region{0}; region < tables.region_count; ++region)
    {
        u16 const full{region_full(tables, region)};
        u64 expected{0};
        u64 const first{region * K_CHUNKS_PER_REGION};
        for (u64 chunk{first};
             chunk < first + K_CHUNKS_PER_REGION && chunk < tables.chunk_count;
             ++chunk)
        {
            if (static_cast<u64>(chunk_free(tables, chunk)) ==
                K_FRAMES_PER_CHUNK)
            {
                ++expected;
            }
        }
        if (static_cast<u64>(full) != expected)
        {
            found.push_back("region " + std::to_string(region) +
                            ": full_chunks " + std::to_string(full) +
                            " != fully free " + std::to_string(expected));
        }
        if (static_cast<u64>(full) > K_CHUNKS_PER_REGION)
        {
            found.push_back("region " + std::to_string(region) +
                            ": full_chunks " + std::to_string(full) +
                            " above 512");
        }
    }
    return found;
}

[[nodiscard]] auto joined(std::vector<std::string> const& lines) -> std::string
{
    std::string out;
    for (std::string const& line : lines)
    {
        if (!out.empty())
        {
            out += "; ";
        }
        out += line;
    }
    return out;
}

/// One allocation the fuzz case handed out and has not returned yet.
struct Run
{
    PhysAddr address;
    usize count;
    PageSize size;
    bool sized;
};

/// What `paint` expects to read and what it writes instead.
struct ByteChange
{
    u8 expected;
    u8 next;
};

/// @return whether `bytes` all held `change.expected`, then fills them with
/// `change.next`
[[nodiscard]] auto paint(Span<u8> bytes, ByteChange change) -> bool
{
    bool clean{true};
    for (u8& byte : bytes)
    {
        clean = clean && byte == change.expected;
        byte = change.next;
    }
    return clean;
}

auto release_run(System& system, std::vector<u8>& live, Run const& run) -> void
{
    if (run.sized)
    {
        system.alloc().free_pages(run.address, run.count, run.size);
    }
    else
    {
        system.alloc().free_pages(run.address, run.count);
    }
    u64 const base{run.address.to_u64() / K_FRAME};
    usize const span{
        run.sized ? static_cast<usize>(K_FRAMES_PER_CHUNK) : run.count,
    };
    CHECK(paint(Span<u8>(live.data() + base, span),
                ByteChange{.expected = u8{1}, .next = K_ZERO}));
}

auto fill_frames(System& system, std::vector<PhysAddr>& pages, usize count)
    -> bool
{
    pages.reserve(count);
    for (usize index{0}; index < count; ++index)
    {
        auto const page{system.alloc().alloc_pages(1)};
        if (!page.has_value())
        {
            return false;
        }
        pages.push_back(page.value());
    }
    return true;
}

/// @return false when the allocator broke its contiguous-run bound
auto step_base(System& system,
               std::vector<u8>& live,
               std::vector<Run>& runs,
               u64 state,
               int& successes,
               u64 total_frames) -> bool
{
    usize const count{static_cast<usize>(state % 8) + 1};
    auto const result{system.alloc().alloc_pages(count)};
    if (!result.has_value())
    {
        CHECK(result.error() == PageError::OutOfMemory);
        return true;
    }
    u64 const base{result.value().to_u64() / K_FRAME};
    if (base + count > total_frames)
    {
        return false;
    }
    CHECK(base / K_FRAMES_PER_CHUNK == (base + count - 1) / K_FRAMES_PER_CHUNK);
    CHECK(paint(Span<u8>(live.data() + base, count),
                ByteChange{.expected = K_ZERO, .next = u8{1}}));
    runs.push_back(Run{
        .address = result.value(),
        .count = count,
        .size = PageSize::Base4k,
        .sized = false,
    });
    ++successes;
    return true;
}

/// @return false when the allocator broke its chunk bound
auto step_huge2m(System& system,
                 std::vector<u8>& live,
                 std::vector<Run>& runs,
                 int& successes,
                 u64 total_frames) -> bool
{
    auto const result{
        system.alloc().alloc_pages(1,
                                   PageSize::Huge2m,
                                   NodeId{
                                       .value = 0,
                                   }),
    };
    if (!result.has_value())
    {
        CHECK(result.error() == PageError::OutOfMemory);
        return true;
    }
    u64 const chunk{result.value().to_u64() / K_CHUNK};
    u64 const base{chunk * K_FRAMES_PER_CHUNK};
    if (base + K_FRAMES_PER_CHUNK > total_frames)
    {
        return false;
    }
    CHECK(paint(
        Span<u8>(live.data() + base, static_cast<usize>(K_FRAMES_PER_CHUNK)),
        ByteChange{.expected = K_ZERO, .next = u8{1}}));
    runs.push_back(Run{
        .address = result.value(),
        .count = 1,
        .size = PageSize::Huge2m,
        .sized = true,
    });
    ++successes;
    return true;
}

/// @return false when a Huge1g request unexpectedly succeeded
auto step_huge1g(System& system) -> bool
{
    auto const huge{
        system.alloc().alloc_pages(1,
                                   PageSize::Huge1g,
                                   NodeId{
                                       .value = 0,
                                   }),
    };
    if (huge.has_value())
    {
        return false;
    }
    CHECK(huge.error() == PageError::OutOfMemory);
    return true;
}

auto release_random(System& system,
                    std::vector<u8>& live,
                    std::vector<Run>& runs,
                    u64 state) -> void
{
    if (runs.empty() || (state % 3) != 0)
    {
        return;
    }
    auto const pick{static_cast<usize>(state % runs.size())};
    Run const run{runs.at(pick)};
    release_run(system, live, run);
    runs.at(pick) = runs.back();
    runs.pop_back();
}

/// @return false when one of the allocation steps broke an allocator bound
auto step_once(System& system,
               std::vector<u8>& live,
               std::vector<Run>& runs,
               u64 state,
               int& successes,
               u64 total_frames) -> bool
{
    u64 const choice{state % 4};
    if (choice <= 1)
    {
        return step_base(system, live, runs, state, successes, total_frames);
    }
    if (choice == 2)
    {
        return step_huge2m(system, live, runs, successes, total_frames);
    }
    return step_huge1g(system);
}

auto expect_oracle(System& system) -> void
{
    auto const found{oracle_violations(system.tables())};
    if (!found.empty())
    {
        std::cerr << joined(found) << '\n';
    }
    CHECK(found.empty());
}

/// @return false when an allocation broke an allocator bound
auto run_fuzz(System& system,
              std::vector<u8>& live,
              std::vector<Run>& runs,
              u64& state,
              int& successes,
              u64 total_frames) -> bool
{
    constexpr int K_ITERATIONS{5000};
    for (int step{0}; step < K_ITERATIONS; ++step)
    {
        state ^= state << 13U;
        state ^= state >> 7U;
        state ^= state << 17U;
        if (!step_once(system, live, runs, state, successes, total_frames))
        {
            return false;
        }
        release_random(system, live, runs, state);
        expect_oracle(system);
    }
    return true;
}

auto release_all(System& system, std::vector<u8>& live, std::vector<Run>& runs)
    -> void
{
    for (Run const& run : runs)
    {
        release_run(system, live, run);
    }
    runs.clear();
}

auto verify_drained(System& system, std::vector<u8>& live, int successes)
    -> void
{
    CHECK(successes > 0);
    CHECK(all_bytes_are(Span<u8 const>(live.data(), live.size()), K_ZERO));
    Tables const fresh{system.tables()};
    for (u64 chunk{0}; chunk < fresh.chunk_count; ++chunk)
    {
        CHECK(chunk_free(fresh, chunk) == K_FRAMES_PER_CHUNK);
    }
    CHECK(region_full(fresh, 0) == fresh.chunk_count);
    expect_oracle(system);
}
} // namespace

TEST_CASE("the allocator satisfies PageSource and LargePageSource")
{
    static_assert(PageSource<FrameAllocator>,
                  "FrameAllocator is a dreadstd page source");
    static_assert(LargePageSource<FrameAllocator>,
                  "FrameAllocator is a dreadstd large-page source");
    static_assert(
        std::is_same_v<decltype(std::declval<FrameAllocator&>().free_pages(
                           std::declval<PhysAddr>(), 0)),
                       Unit>,
        "free_pages reports a value-less success, per PageSource");
    static_assert(!std::is_copy_constructible_v<FrameAllocator>,
                  "a page source is not copyable");
    static_assert(!std::is_copy_assignable_v<FrameAllocator>,
                  "a page source is not copy-assignable");
    static_assert(!std::is_move_constructible_v<FrameAllocator>,
                  "a page source is not movable");
    static_assert(!std::is_move_assignable_v<FrameAllocator>,
                  "a page source is not move-assignable");
    static_assert(sizeof(ChunkBits) == CACHE_LINE,
                  "ChunkBits is one cache line");
    static_assert(alignof(ChunkBits) == CACHE_LINE,
                  "ChunkBits is cache-line aligned");
    static_assert(sizeof(ChunkEntry) == CACHE_LINE,
                  "ChunkEntry is one cache line");
    static_assert(alignof(ChunkEntry) == CACHE_LINE,
                  "ChunkEntry is cache-line aligned");
    static_assert(sizeof(RegionEntry) == CACHE_LINE,
                  "RegionEntry is one cache line");
    static_assert(alignof(RegionEntry) == CACHE_LINE,
                  "RegionEntry is cache-line aligned");
    static_assert(alignof(FrameAllocator) == CACHE_LINE,
                  "the hint cache line aligns the allocator");
    static_assert(sizeof(FrameAllocator) % CACHE_LINE == 0,
                  "the hint cache line ends the allocator on a line boundary");
    CHECK(true);
}

TEST_CASE("init marks every usable frame free")
{
    System system(map_one_chunk());
    CHECK(reinterpret_cast<std::uintptr_t>(system.carve()) % CACHE_LINE == 0U);
    CHECK(system.meta().bytes % CACHE_LINE == 0U);

    Tables const tables{system.tables()};
    CHECK(reinterpret_cast<std::uintptr_t>(tables.bits) % CACHE_LINE == 0U);
    CHECK(reinterpret_cast<std::uintptr_t>(tables.entries) % CACHE_LINE == 0U);
    CHECK(reinterpret_cast<std::uintptr_t>(tables.regions) % CACHE_LINE == 0U);
    CHECK(tables.chunk_count == 1);
    CHECK(tables.region_count == 1);
    CHECK(chunk_free(tables, 0) == 512);
    CHECK(chunk_huge(tables, 0) == 0);
    CHECK(region_full(tables, 0) == 1);
    expect_oracle(system);
}

TEST_CASE("init returns a directly initializable allocator")
{
    std::vector<UsableRange> map{range(0, K_CHUNK)};
    Span<UsableRange const> const spans{map.data(), map.size()};
    Metadata const meta{FrameAllocator::metadata_for(spans)};
    u64 const top{highest_end(map)};
    std::vector<u8> backing(
        static_cast<usize>(top) + meta.bytes + K_ALIGN_SLACK, K_ZERO);
    u8* const hhdm{align64(backing.data())};
    std::memset(hhdm, K_POISON, static_cast<usize>(top));
    FrameAllocator allocator{
        FrameAllocator::init(PhysAddr::from_u64(top), spans, hhdm),
    };

    auto const page{allocator.alloc_pages(usize{1})};
    REQUIRE(page.has_value());
    CHECK(page.value().to_u64() % PAGE_SIZE == 0);
    CHECK(all_bytes_are(Span<u8 const>(hhdm + page.value().to_u64(), PAGE_SIZE),
                        K_ZERO));
    allocator.free_pages(page.value(), usize{1});
    CHECK(all_bytes_are(Span<u8 const>(hhdm + page.value().to_u64(), PAGE_SIZE),
                        K_ZERO));
}

TEST_CASE("alloc_pages returns contiguous, zeroed, aligned frames")
{
    System system(map_one_chunk());

    auto const first{system.alloc().alloc_pages(3)};
    REQUIRE(first.has_value());
    u64 const base{first.value().to_u64()};
    CHECK(base % PAGE_SIZE == 0);
    CHECK(all_bytes_are(Span<u8 const>(system.at(base), 3 * K_FRAME), K_ZERO));
    CHECK(system.at(base)[3 * K_FRAME] == K_POISON);
    expect_oracle(system);

    auto const second{system.alloc().alloc_pages(5)};
    REQUIRE(second.has_value());
    u64 const next{second.value().to_u64()};
    CHECK(next == base + (3 * K_FRAME));
    CHECK(all_bytes_are(Span<u8 const>(system.at(next), 5 * K_FRAME), K_ZERO));
    CHECK(system.at(next)[5 * K_FRAME] == K_POISON);
    expect_oracle(system);
}

TEST_CASE("alloc_pages refuses a zero and an over-word count")
{
    System system(map_one_chunk());

    auto const zero{system.alloc().alloc_pages(0)};
    REQUIRE_FALSE(zero.has_value());
    CHECK(zero.error() == PageError::InvalidCount);

    auto const over{system.alloc().alloc_pages(65)};
    REQUIRE_FALSE(over.has_value());
    CHECK(over.error() == PageError::InvalidCount);
}

TEST_CASE("Huge2m takes one whole chunk and reports the size")
{
    System system(map_one_chunk());

    auto const page{
        system.alloc().alloc_pages(1,
                                   PageSize::Huge2m,
                                   NodeId{
                                       .value = 0,
                                   }),
    };
    REQUIRE(page.has_value());
    u64 const base{page.value().to_u64()};
    CHECK(base % K_CHUNK == 0);

    Tables const tables{system.tables()};
    CHECK(chunk_free(tables, 0) == 0);
    CHECK(chunk_huge(tables, 0) == 1);
    CHECK(system.alloc().page_size_of(page.value()) == PageSize::Huge2m);
    CHECK(system.alloc().node_of(page.value()).value == 0);
    expect_oracle(system);
}

TEST_CASE("Huge2m has one winner among racing threads")
{
    System system(map_one_chunk());

    constexpr int K_THREADS{8};
    std::atomic<int> wins{0};
    std::vector<std::thread> workers;
    workers.reserve(static_cast<usize>(K_THREADS));
    for (int index{0}; index < K_THREADS; ++index)
    {
        workers.emplace_back(
            [&system, &wins] -> void
            {
                auto const page{
                    system.alloc().alloc_pages(
                        1, PageSize::Huge2m, NodeId{.value = 0}),
                };
                if (page.has_value())
                {
                    wins.fetch_add(1);
                }
            });
    }
    for (auto& worker : workers)
    {
        worker.join();
    }
    CHECK(wins.load() == 1);
    expect_oracle(system);
}

TEST_CASE("Huge1g takes a whole region and reports the size")
{
    System system(map_one_region());

    auto const page{
        system.alloc().alloc_pages(1,
                                   PageSize::Huge1g,
                                   NodeId{
                                       .value = 0,
                                   }),
    };
    REQUIRE(page.has_value());
    CHECK(page.value().to_u64() % K_REGION == 0);

    Tables const tables{system.tables()};
    CHECK(region_full(tables, 0) == 0);
    CHECK(region_huge(tables, 0) == 1);
    CHECK(system.alloc().page_size_of(page.value()) == PageSize::Huge1g);
    expect_oracle(system);
}

TEST_CASE("Huge1g has one winner among racing threads")
{
    System system(map_one_region());

    constexpr int K_THREADS{8};
    std::atomic<int> wins{0};
    std::vector<std::thread> workers;
    workers.reserve(static_cast<usize>(K_THREADS));
    for (int index{0}; index < K_THREADS; ++index)
    {
        workers.emplace_back(
            [&system, &wins] -> void
            {
                auto const page{
                    system.alloc().alloc_pages(
                        1, PageSize::Huge1g, NodeId{.value = 0}),
                };
                if (page.has_value())
                {
                    wins.fetch_add(1);
                }
            });
    }
    for (auto& worker : workers)
    {
        worker.join();
    }
    CHECK(wins.load() == 1);
    expect_oracle(system);
}

TEST_CASE("an MMIO hole stops a region from ever serving Huge1g")
{
    System system(map_hole_region());

    Tables const tables{system.tables()};
    CHECK(tables.chunk_count == 512);
    CHECK(tables.region_count == 1);
    CHECK(chunk_free(tables, 256) == 0);
    CHECK(chunk_free(tables, 0) == 512);
    CHECK(region_full(tables, 0) == 511);

    auto const huge{
        system.alloc().alloc_pages(1,
                                   PageSize::Huge1g,
                                   NodeId{
                                       .value = 0,
                                   }),
    };
    REQUIRE_FALSE(huge.has_value());
    CHECK(huge.error() == PageError::OutOfMemory);

    auto const chunk{
        system.alloc().alloc_pages(1,
                                   PageSize::Huge2m,
                                   NodeId{
                                       .value = 0,
                                   }),
    };
    REQUIRE(chunk.has_value());
    expect_oracle(system);
}

TEST_CASE("free_pages restores the counter exactly")
{
    System system(map_one_chunk());

    auto const run{system.alloc().alloc_pages(3)};
    REQUIRE(run.has_value());
    CHECK(chunk_free(system.tables(), 0) == 509);
    expect_oracle(system);

    system.alloc().free_pages(run.value(), 3);
    CHECK(chunk_free(system.tables(), 0) == 512);
    expect_oracle(system);
}

TEST_CASE("a double free traps")
{
    System system(map_one_chunk());

    auto const run{system.alloc().alloc_pages(1)};
    REQUIRE(run.has_value());
    PhysAddr const frame{run.value()};
    system.alloc().free_pages(frame, 1);
    CHECK(dies_by_signal([&system, frame] -> void
                         { system.alloc().free_pages(frame, 1); }));
}

TEST_CASE("a free count past the allocation traps")
{
    System system(map_one_chunk());

    auto const run{system.alloc().alloc_pages(1)};
    REQUIRE(run.has_value());
    PhysAddr const frame{run.value()};
    CHECK(dies_by_signal([&system, frame] -> void
                         { system.alloc().free_pages(frame, 2); }));
}

TEST_CASE("concurrent alloc and free pairs keep the oracle")
{
    System system(map_one_chunk());

    constexpr int K_THREADS{8};
    constexpr int K_ITERATIONS{2000};
    std::atomic<u64> successes{0};
    std::vector<std::thread> workers;
    workers.reserve(static_cast<usize>(K_THREADS));
    for (int index{0}; index < K_THREADS; ++index)
    {
        workers.emplace_back(
            [&system, &successes] -> void
            {
                for (int round{0}; round < K_ITERATIONS; ++round)
                {
                    auto const run{system.alloc().alloc_pages(1)};
                    if (run.has_value())
                    {
                        successes.fetch_add(u64{1});
                        system.alloc().free_pages(run.value(), 1);
                    }
                }
            });
    }
    for (auto& worker : workers)
    {
        worker.join();
    }
    CHECK(successes.load() > 0);
    expect_oracle(system);
}

namespace
{
/// Base-churn round budget per worker in the park-phase race test.
constexpr int K_BASE_ROUNDS{20000};

/// Churns single base pages until `stop` is set, then parks until `release`.
auto churn_until_parked(System& system,
                        std::atomic<bool> const& stop,
                        std::atomic<int>& parked,
                        std::atomic<bool> const& release) -> void
{
    for (int round{0};
         round < K_BASE_ROUNDS && !stop.load(std::memory_order_acquire);
         ++round)
    {
        auto const run{system.alloc().alloc_pages(1)};
        if (run.has_value())
        {
            system.alloc().free_pages(run.value(), 1);
        }
    }
    parked.fetch_add(1, std::memory_order_release);
    while (!release.load(std::memory_order_acquire))
    {
        std::this_thread::yield();
    }
}

/// Churns one huge size until `wanted` wins or `max_attempts` tries, freeing
/// each win into `wins`.
auto churn_huge_wins(System& system,
                     PageSize size,
                     std::atomic<int>& wins,
                     int wanted,
                     int max_attempts) -> void
{
    for (int count{0}, attempts{0}; count < wanted && attempts < max_attempts;
         ++attempts)
    {
        auto const page{
            system.alloc().alloc_pages(1,
                                       size,
                                       NodeId{
                                           .value = 0,
                                       }),
        };
        if (page.has_value())
        {
            wins.fetch_add(1);
            ++count;
            system.alloc().free_pages(page.value(), 1, size);
        }
    }
}
} // namespace

TEST_CASE("base churn survives huge page churn")
{
    System system(map_one_region());

    constexpr int K_BASE_THREADS{4};
    constexpr int K_HUGE_WINS_WANTED{3};
    constexpr int K_HUGE_MAX_ATTEMPTS{1000};
    std::atomic<bool> stop{false};
    std::atomic<bool> release{false};
    std::atomic<int> parked{0};
    std::atomic<int> huge2m_wins{0};
    std::atomic<int> huge1g_wins{0};
    std::vector<std::thread> workers;
    workers.reserve(static_cast<usize>(K_BASE_THREADS));
    for (int index{0}; index < K_BASE_THREADS; ++index)
    {
        workers.emplace_back(
            [&system, &stop, &parked, &release] -> void
            { churn_until_parked(system, stop, parked, release); });
    }
    stop.store(true, std::memory_order_release);
    while (parked.load(std::memory_order_acquire) < K_BASE_THREADS)
    {
        std::this_thread::yield();
    }

    // The park phase makes the interleavings deterministic: the base threads
    // are stopped and hold nothing, so every huge request wins and the wins
    // below are assertions, not hopes. The runs still cross the base<->huge
    // transitions that the churn phase set up.
    churn_huge_wins(system,
                    PageSize::Huge2m,
                    huge2m_wins,
                    K_HUGE_WINS_WANTED,
                    K_HUGE_MAX_ATTEMPTS);
    CHECK(huge2m_wins.load() >= K_HUGE_WINS_WANTED);
    expect_oracle(system);

    churn_huge_wins(system,
                    PageSize::Huge1g,
                    huge1g_wins,
                    K_HUGE_WINS_WANTED,
                    K_HUGE_MAX_ATTEMPTS);
    CHECK(huge1g_wins.load() >= K_HUGE_WINS_WANTED);
    expect_oracle(system);

    release.store(true, std::memory_order_release);
    for (auto& worker : workers)
    {
        worker.join();
    }
    // The oracle reads at rest: while any worker is still running, an alloc's
    // bits are cleared before its count CAS lands and the two-word invariant
    // legitimately diverges for that window.
    expect_oracle(system);
    CHECK(system.alloc().alloc_pages(1).has_value());
}

TEST_CASE("exhaustion and a stale hint")
{
    System system(map_two_chunks());

    constexpr int K_FRAMES{2 * 512};
    std::vector<PhysAddr> pages;
    REQUIRE(fill_frames(system, pages, static_cast<usize>(K_FRAMES)));

    auto const exhausted{system.alloc().alloc_pages(1)};
    REQUIRE_FALSE(exhausted.has_value());
    CHECK(exhausted.error() == PageError::OutOfMemory);
    expect_oracle(system);

    PhysAddr const released{pages.back()};
    system.alloc().free_pages(released, 1);
    auto const reused{system.alloc().alloc_pages(1)};
    REQUIRE(reused.has_value());
    CHECK(reused.value().to_u64() == released.to_u64());
    expect_oracle(system);
}

TEST_CASE("random alloc and free interleavings match the bitmap oracle")
{
    System system(map_four_chunks());

    Tables const tables{system.tables()};
    u64 const total_frames{tables.chunk_count * K_FRAMES_PER_CHUNK};
    std::vector<u8> live(static_cast<usize>(total_frames), K_ZERO);
    std::vector<Run> runs;

    u64 state{0x9E3779B97F4A7C15};
    int successes{0};
    REQUIRE(run_fuzz(system, live, runs, state, successes, total_frames));
    release_all(system, live, runs);
    verify_drained(system, live, successes);
}
