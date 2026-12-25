// Tests for dreados::boot::memory::build_usable_map and exclude -- the boot
// bridge from the Limine memory map to page-aligned usable spans.
//
// The cases are derived from the documented contract, not the implementation:
// non-usable entries are dropped, usable spans are clipped to whole pages,
// sorted and merged, and a carve-out may only remove bytes the map covers. The
// traps (address overflow, capacity, zero or uncovered exclusion) run in forked
// children through death.hpp, because a trap kills the process.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "death.hpp"
#include "kernel/boot/mm/memmap.hpp"

#include <doctest/doctest.h>
#include <vector>

using dreadstd::mm::PhysAddr;
using dreadstd::core::Span;
using dreadstd::core::u64;
using dreadstd::core::usize;
using dreados::boot::memory::BootRegion;
using dreados::boot::memory::build_usable_map;
using dreadstd_test::dies_by_signal;
using dreados::boot::memory::exclude;
using dreados::boot::memory::K_USABLE_TYPE;
using dreados::boot::memory::MAX_USABLE_RANGES;
using dreados::boot::memory::UsableMap;
using dreados::mm::UsableRange;

namespace
{
using dreadstd::mm::PAGE_SIZE;

constexpr u64 K_PAGE{PAGE_SIZE};

/// @return a memory-map entry of `type` covering `[base, base + length)`
[[nodiscard]] auto region(u64 base, u64 length, u64 type = K_USABLE_TYPE)
    -> BootRegion
{
    return BootRegion{
        .base = base,
        .length = length,
        .type = type,
    };
}

/// @return the bridge's view of `regions`
[[nodiscard]] auto map_of(std::vector<BootRegion> const& regions) -> UsableMap
{
    return build_usable_map(
        Span<BootRegion const>(regions.data(), regions.size()));
}

/// Checks one span's start and length.
auto expect_range(UsableMap const& map, usize index, u64 start, u64 bytes)
    -> void
{
    auto const spans{map.span()};
    REQUIRE(index < spans.size());
    CHECK(spans[index].start.to_u64() == start);
    CHECK(spans[index].bytes == bytes);
}

/// Checks one span's page alignment and non-emptiness.
auto expect_span(UsableRange const& range) -> void
{
    CHECK(range.start.to_u64() % K_PAGE == 0);
    CHECK(range.bytes % K_PAGE == 0);
    CHECK(range.bytes > usize{0});
}

/// Checks that `spans[index]` starts after `spans[index - 1]` ends.
auto expect_ordered(Span<UsableRange const> spans, usize index) -> void
{
    u64 const previous_end{
        spans[index - 1].start.to_u64() + spans[index - 1].bytes,
    };
    CHECK(previous_end < spans[index].start.to_u64());
}

/// Checks the invariants every map states: whole pages, strictly ascending,
/// non-empty and never adjacent.
auto expect_normalized(UsableMap const& map) -> void
{
    auto const spans{map.span()};
    for (usize index{0}; index < spans.size(); ++index)
    {
        expect_span(spans[index]);
    }
    for (usize index{1}; index < spans.size(); ++index)
    {
        expect_ordered(spans, index);
    }
}

/// @return a map of `count` one-page spans, each separated by one empty page
[[nodiscard]] auto disjoint_pages(usize count) -> UsableMap
{
    std::vector<BootRegion> regions;
    regions.reserve(count);
    for (usize index{0}; index < count; ++index)
    {
        regions.push_back(region(index * 2 * K_PAGE, K_PAGE));
    }
    return map_of(regions);
}
} // namespace

TEST_CASE("an empty map has no spans and no bytes")
{
    UsableMap const map{map_of({})};

    CHECK(map.span().empty());
    CHECK(map.bytes_total() == u64{0});
}

TEST_CASE("non-usable entries are dropped")
{
    std::vector<BootRegion> const regions{
        region(0, K_PAGE, u64{1}),
        region(K_PAGE, K_PAGE, K_USABLE_TYPE),
        region(2 * K_PAGE, K_PAGE, u64{2}),
        region(3 * K_PAGE, K_PAGE, u64{3}),
    };

    UsableMap const map{map_of(regions)};

    REQUIRE(map.span().size() == usize{1});
    expect_range(map, 0, K_PAGE, K_PAGE);
    CHECK(map.bytes_total() == K_PAGE);
}

TEST_CASE("a span is clipped to whole pages")
{
    u64 const base{K_PAGE + 100};
    u64 const length{3 * K_PAGE};
    std::vector<BootRegion> const regions{region(base, length)};

    UsableMap const map{map_of(regions)};

    REQUIRE(map.span().size() == usize{1});
    expect_range(map, 0, 2 * K_PAGE, 2 * K_PAGE);
    CHECK(map.bytes_total() == 2 * K_PAGE);
    expect_normalized(map);
}

TEST_CASE("a span with no whole page inside is dropped")
{
    std::vector<BootRegion> const regions{
        region(100, 200),
        region(K_PAGE - 1, 2),
    };

    UsableMap const map{map_of(regions)};

    CHECK(map.span().empty());
    CHECK(map.bytes_total() == u64{0});
}

TEST_CASE("shuffled spans come back sorted")
{
    std::vector<BootRegion> const regions{
        region(6 * K_PAGE, K_PAGE),
        region(0, K_PAGE),
        region(4 * K_PAGE, K_PAGE),
        region(2 * K_PAGE, K_PAGE),
    };

    UsableMap const map{map_of(regions)};

    REQUIRE(map.span().size() == usize{4});
    expect_range(map, 0, 0, K_PAGE);
    expect_range(map, 1, 2 * K_PAGE, K_PAGE);
    expect_range(map, 2, 4 * K_PAGE, K_PAGE);
    expect_range(map, 3, 6 * K_PAGE, K_PAGE);
    expect_normalized(map);
}

TEST_CASE("adjacent spans merge")
{
    std::vector<BootRegion> const regions{
        region(K_PAGE, K_PAGE),
        region(0, K_PAGE),
    };

    UsableMap const map{map_of(regions)};

    REQUIRE(map.span().size() == usize{1});
    expect_range(map, 0, 0, 2 * K_PAGE);
    CHECK(map.bytes_total() == 2 * K_PAGE);
    expect_normalized(map);
}

TEST_CASE("overlapping spans merge")
{
    std::vector<BootRegion> const regions{
        region(0, 2 * K_PAGE),
        region(K_PAGE, 2 * K_PAGE),
    };

    UsableMap const map{map_of(regions)};

    REQUIRE(map.span().size() == usize{1});
    expect_range(map, 0, 0, 3 * K_PAGE);
    CHECK(map.bytes_total() == 3 * K_PAGE);
}

TEST_CASE("a span inserted between two neighbours bridges them")
{
    std::vector<BootRegion> const regions{
        region(0, K_PAGE),
        region(2 * K_PAGE, K_PAGE),
        region(K_PAGE, K_PAGE),
    };

    UsableMap const map{map_of(regions)};

    REQUIRE(map.span().size() == usize{1});
    expect_range(map, 0, 0, 3 * K_PAGE);
}

TEST_CASE("many adjacent entries merge without hitting the capacity bound")
{
    constexpr usize K_COUNT{MAX_USABLE_RANGES * 2};
    std::vector<BootRegion> regions;
    regions.reserve(K_COUNT);
    for (usize index{0}; index < K_COUNT; ++index)
    {
        regions.push_back(region(index * K_PAGE, K_PAGE));
    }

    UsableMap const map{map_of(regions)};

    REQUIRE(map.span().size() == usize{1});
    expect_range(map, 0, 0, K_COUNT * K_PAGE);
    CHECK(map.bytes_total() == K_COUNT * K_PAGE);
}

TEST_CASE("exclude trims the start of a span")
{
    UsableMap map{map_of({region(0, 4 * K_PAGE)})};

    exclude(map, PhysAddr::from_u64(0), K_PAGE);

    REQUIRE(map.span().size() == usize{1});
    expect_range(map, 0, K_PAGE, 3 * K_PAGE);
    CHECK(map.bytes_total() == 3 * K_PAGE);
    expect_normalized(map);
}

TEST_CASE("exclude carves the middle of a span into two")
{
    UsableMap map{map_of({region(0, 4 * K_PAGE)})};

    exclude(map, PhysAddr::from_u64(K_PAGE), K_PAGE);

    REQUIRE(map.span().size() == usize{2});
    expect_range(map, 0, 0, K_PAGE);
    expect_range(map, 1, 2 * K_PAGE, 2 * K_PAGE);
    CHECK(map.bytes_total() == 3 * K_PAGE);
    expect_normalized(map);
}

TEST_CASE("exclude trims the end of a span")
{
    UsableMap map{map_of({region(0, 4 * K_PAGE)})};

    exclude(map, PhysAddr::from_u64(3 * K_PAGE), K_PAGE);

    REQUIRE(map.span().size() == usize{1});
    expect_range(map, 0, 0, 3 * K_PAGE);
    CHECK(map.bytes_total() == 3 * K_PAGE);
}

TEST_CASE("exclude of a whole span removes it and keeps the others")
{
    std::vector<BootRegion> const regions{
        region(0, K_PAGE),
        region(2 * K_PAGE, K_PAGE),
    };
    UsableMap map{map_of(regions)};

    exclude(map, PhysAddr::from_u64(0), K_PAGE);

    REQUIRE(map.span().size() == usize{1});
    expect_range(map, 0, 2 * K_PAGE, K_PAGE);
    CHECK(map.bytes_total() == K_PAGE);
    expect_normalized(map);
}

TEST_CASE("exclude of every byte empties the map")
{
    UsableMap map{map_of({region(K_PAGE, 4 * K_PAGE)})};

    exclude(map, PhysAddr::from_u64(K_PAGE), 4 * K_PAGE);

    CHECK(map.span().empty());
    CHECK(map.bytes_total() == u64{0});
}

TEST_CASE("exclude refuses a range that runs past its span")
{
    CHECK(dies_by_signal(
        [] -> void
        {
            UsableMap map{map_of({region(0, K_PAGE)})};
            exclude(map, PhysAddr::from_u64(0), 2 * K_PAGE);
        }));
}

TEST_CASE("exclude refuses a range in the gap between spans")
{
    CHECK(dies_by_signal(
        [] -> void
        {
            UsableMap map{
                map_of({region(0, K_PAGE), region(2 * K_PAGE, K_PAGE)})};
            exclude(map, PhysAddr::from_u64(K_PAGE), K_PAGE);
        }));
}

TEST_CASE("exclude refuses a range before or after the map")
{
    CHECK(dies_by_signal(
        [] -> void
        {
            UsableMap map{map_of({region(K_PAGE, K_PAGE)})};
            exclude(map, PhysAddr::from_u64(0), K_PAGE);
        }));
    CHECK(dies_by_signal(
        [] -> void
        {
            UsableMap map{map_of({region(0, K_PAGE)})};
            exclude(map, PhysAddr::from_u64(2 * K_PAGE), K_PAGE);
        }));
}

TEST_CASE("exclude of zero bytes traps")
{
    CHECK(dies_by_signal(
        [] -> void
        {
            UsableMap map{map_of({region(0, K_PAGE)})};
            exclude(map, PhysAddr::from_u64(0), usize{0});
        }));
}

TEST_CASE("an address plus its length overflowing traps")
{
    constexpr u64 K_MAX{~u64{0}};
    CHECK(dies_by_signal(
        [] -> void
        {
            std::vector<BootRegion> const regions{region(K_MAX, 2)};
            (void)build_usable_map(
                Span<BootRegion const>(regions.data(), regions.size()));
        }));
}

TEST_CASE("an exclusion whose end overflows traps")
{
    constexpr u64 K_MAX{~u64{0}};
    CHECK(dies_by_signal(
        [] -> void
        {
            UsableMap map{map_of({region(0, 4 * K_PAGE)})};
            exclude(map, PhysAddr::from_u64(K_MAX - 2), 4);
        }));
}

TEST_CASE("a map with exactly the maximum number of spans is accepted")
{
    UsableMap const map{disjoint_pages(MAX_USABLE_RANGES)};

    CHECK(map.span().size() == MAX_USABLE_RANGES);
    expect_normalized(map);
}

TEST_CASE("one span past the capacity bound traps")
{
    CHECK(dies_by_signal([] -> void
                         { (void)disjoint_pages(MAX_USABLE_RANGES + 1); }));
}

TEST_CASE("splitting a full map traps instead of overflowing it")
{
    CHECK(dies_by_signal(
        [] -> void
        {
            UsableMap map{disjoint_pages(MAX_USABLE_RANGES)};
            exclude(map, PhysAddr::from_u64(K_PAGE / 2), K_PAGE / 4);
        }));
}

TEST_CASE("bytes_total sums the clipped spans")
{
    std::vector<BootRegion> const regions{
        region(0, K_PAGE + (K_PAGE / 2)),
        region((3 * K_PAGE) + 100, 2 * K_PAGE),
    };

    UsableMap const map{map_of(regions)};

    REQUIRE(map.span().size() == usize{2});
    expect_range(map, 0, 0, K_PAGE);
    expect_range(map, 1, 4 * K_PAGE, K_PAGE);
    CHECK(map.bytes_total() == 2 * K_PAGE);
    expect_normalized(map);
}
