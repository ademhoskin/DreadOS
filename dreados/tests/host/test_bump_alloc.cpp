// Tests for dreados::boot::memory::BumpAllocator -- the boot frame allocator.
//
// The cases are derived from the class's stated contract, not from the
// implementation. The two traps (a bad region in `over`, and any `free_pages`)
// run in forked children, because a trap cannot be observed in-process: the
// pattern is the one dreadstd/tests/death.hpp records.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "death.hpp"
#include "kernel/boot/mm/bump_alloc.hpp"

#include <algorithm>
#include <doctest/doctest.h>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/mm/addr.hpp>
#include <dreadstd/mm/pages.hpp>
#include <type_traits>
#include <vector>

using dreados::boot::memory::BumpAllocator;
using dreadstd_test::dies_by_signal;
using dreadstd::mm::PAGE_SIZE;
using dreadstd::mm::PageError;
using dreadstd::mm::PhysAddr;
using dreadstd::core::Span;
using dreadstd::core::u8;
using dreadstd::core::usize;

namespace
{
using dreadstd::mm::PageSource;
using dreadstd::core::u64;
using dreadstd::core::Unit;

/// How many frames each fixture region carries.
constexpr usize K_FRAMES{8};

/// The region's first byte. Page-aligned but nonzero, so a returned address
/// that equals it proves the allocator kept the base it was given.
constexpr u64 K_START_PHYS{0x2000};

/// The byte the backing store starts as. Every frame handed out must overwrite
/// it with zero, and every byte the allocator does not hand out must keep it.
constexpr u8 K_POISON{0xAA};

/// @return whether every byte in `bytes` equals `value`
[[nodiscard]] auto all_bytes_are(Span<u8 const> bytes, u8 value) -> bool
{
    return std::ranges::all_of(bytes,
                               [value](u8 byte) { return byte == value; });
}

/// One region and the heap block that stands in for its HHDM mapping.
///
/// `m_bytes` is the virtual address of physical 0, so the byte at physical `p`
/// is `m_bytes[p]`; sizing the block at `K_START_PHYS + K_FRAMES * PAGE_SIZE`
/// makes the whole region addressable that way. Poisoned before `over` runs, so
/// a handed-out frame that is not zeroed fails the assertion.
class Region
{
public:
    Region()
        : m_bytes(static_cast<usize>(K_START_PHYS) + (K_FRAMES * PAGE_SIZE),
                  K_POISON)
        , m_alloc(BumpAllocator::over(
              PhysAddr::from_u64(K_START_PHYS), K_FRAMES, m_bytes.data()))
    {
    }

    [[nodiscard]] auto alloc() noexcept -> BumpAllocator&
    {
        return m_alloc;
    }

    /// @return the backing byte for physical address `page`
    [[nodiscard]] auto at(PhysAddr page) noexcept -> u8*
    {
        return m_bytes.data() + page.to_u64();
    }

private:
    std::vector<u8> m_bytes;
    BumpAllocator m_alloc;
};

// The shape obligations are compile-time: they either hold for every run or the
// suite does not build.
static_assert(PageSource<BumpAllocator>,
              "BumpAllocator is a dreadstd page source");
static_assert(
    std::is_same_v<decltype(BumpAllocator::free_pages(PhysAddr{}, usize{})),
                   Unit>,
    "free_pages reports a value-less success, per PageSource");
static_assert(!std::is_copy_constructible_v<BumpAllocator>,
              "a page source is not copyable");
static_assert(!std::is_copy_assignable_v<BumpAllocator>,
              "a page source is not copy-assignable");
static_assert(!std::is_move_constructible_v<BumpAllocator>,
              "a page source is not movable");
static_assert(!std::is_move_assignable_v<BumpAllocator>,
              "a page source is not move-assignable");
} // namespace

TEST_CASE("over() accepts an aligned, non-empty region")
{
    Region region;

    CHECK(region.alloc().free_frames() == K_FRAMES);
    CHECK(region.alloc().allocated_frames() == usize{0});
}

TEST_CASE("over() traps when the start is not page-aligned")
{
    CHECK(dies_by_signal(
        [] -> void
        {
            std::vector<u8> backing(2 * PAGE_SIZE, u8{0});
            (void)BumpAllocator::over(
                PhysAddr::from_u64(PAGE_SIZE / 2), 1, backing.data());
        }));
}

TEST_CASE("over() traps when the frame count is zero")
{
    CHECK(dies_by_signal(
        [] -> void
        {
            std::vector<u8> backing(PAGE_SIZE, u8{0});
            (void)BumpAllocator::over(PhysAddr::from_u64(0), 0, backing.data());
        }));
}

TEST_CASE("alloc_pages(0) is InvalidCount and leaves the cursor alone")
{
    Region region;

    auto const result{region.alloc().alloc_pages(0)};

    REQUIRE_FALSE(result.has_value());
    CHECK(result.error() == PageError::InvalidCount);
    CHECK(region.alloc().free_frames() == K_FRAMES);
    CHECK(region.alloc().allocated_frames() == usize{0});
}

TEST_CASE("alloc_pages past the remaining frames is OutOfMemory and leaves the "
          "cursor alone")
{
    Region region;

    auto const result{region.alloc().alloc_pages(K_FRAMES + 1)};

    REQUIRE_FALSE(result.has_value());
    CHECK(result.error() == PageError::OutOfMemory);
    CHECK(region.alloc().free_frames() == K_FRAMES);
    CHECK(region.alloc().allocated_frames() == usize{0});
}

TEST_CASE("alloc_pages returns contiguous, page-aligned frames and only moves "
          "forward")
{
    Region region;

    auto const first{region.alloc().alloc_pages(2)};
    REQUIRE(first.has_value());
    CHECK(first.value().to_u64() == K_START_PHYS);
    CHECK(first.value().to_u64() % PAGE_SIZE == 0);
    CHECK(region.alloc().free_frames() == K_FRAMES - 2);
    CHECK(region.alloc().allocated_frames() == usize{2});

    auto const second{region.alloc().alloc_pages(3)};
    REQUIRE(second.has_value());
    CHECK(second.value().to_u64() == first.value().to_u64() + (2 * PAGE_SIZE));
    CHECK(second.value().to_u64() % PAGE_SIZE == 0);
    CHECK(region.alloc().free_frames() == K_FRAMES - 5);
    CHECK(region.alloc().allocated_frames() == usize{5});
}

TEST_CASE(
    "every handed-out frame is zeroed and nothing past the run is touched")
{
    Region region;

    auto const first{region.alloc().alloc_pages(3)};
    REQUIRE(first.has_value());
    CHECK(all_bytes_are(Span<u8 const>(region.at(first.value()), 3 * PAGE_SIZE),
                        u8{0}));
    CHECK(region.at(first.value())[3 * PAGE_SIZE] == K_POISON);

    auto const second{region.alloc().alloc_pages(2)};
    REQUIRE(second.has_value());
    CHECK(all_bytes_are(
        Span<u8 const>(region.at(second.value()), 2 * PAGE_SIZE), u8{0}));
    CHECK(region.at(second.value())[2 * PAGE_SIZE] == K_POISON);
}

TEST_CASE("alloc_pages can consume the whole region exactly")
{
    Region region;

    auto const all{region.alloc().alloc_pages(K_FRAMES)};
    REQUIRE(all.has_value());
    CHECK(all.value().to_u64() == K_START_PHYS);
    CHECK(region.alloc().free_frames() == usize{0});
    CHECK(region.alloc().allocated_frames() == K_FRAMES);

    auto const overrun{region.alloc().alloc_pages(1)};
    REQUIRE_FALSE(overrun.has_value());
    CHECK(overrun.error() == PageError::OutOfMemory);
}

TEST_CASE("take_carve_out(0) is InvalidCount and leaves the account alone")
{
    Region region;

    auto const result{region.alloc().take_carve_out(0)};

    REQUIRE_FALSE(result.has_value());
    CHECK(result.error() == PageError::InvalidCount);
    CHECK(region.alloc().free_frames() == K_FRAMES);
    CHECK(region.alloc().allocated_frames() == usize{0});
}

TEST_CASE("take_carve_out rounds its advance up to a whole frame")
{
    Region region;

    auto const one_byte{region.alloc().take_carve_out(1)};
    REQUIRE(one_byte.has_value());
    CHECK(one_byte.value().to_u64() == K_START_PHYS);
    CHECK(region.alloc().allocated_frames() == usize{1});
    CHECK(region.alloc().free_frames() == K_FRAMES - 1);

    auto const over_frame{region.alloc().take_carve_out(PAGE_SIZE + 1)};
    REQUIRE(over_frame.has_value());
    CHECK(over_frame.value().to_u64() == K_START_PHYS + PAGE_SIZE);
    CHECK(region.alloc().allocated_frames() == usize{3});
    CHECK(region.alloc().free_frames() == K_FRAMES - 3);
}

TEST_CASE("the next allocation starts past the carve")
{
    Region region;

    auto const carve{region.alloc().take_carve_out(PAGE_SIZE + 1)};
    REQUIRE(carve.has_value());
    CHECK(carve.value().to_u64() % PAGE_SIZE == 0);

    auto const next{region.alloc().alloc_pages(1)};
    REQUIRE(next.has_value());
    CHECK(next.value().to_u64() == carve.value().to_u64() + (2 * PAGE_SIZE));
    CHECK(next.value().to_u64() % PAGE_SIZE == 0);
    CHECK(all_bytes_are(Span<u8 const>(region.at(next.value()), PAGE_SIZE),
                        u8{0}));
    CHECK(region.at(next.value())[PAGE_SIZE] == K_POISON);
    CHECK(all_bytes_are(
        Span<u8 const>(region.at(carve.value()) + PAGE_SIZE, PAGE_SIZE),
        K_POISON));
}

TEST_CASE("take_carve_out past the remaining bytes is OutOfMemory and leaves "
          "the account alone")
{
    Region region;

    auto const result{
        region.alloc().take_carve_out((K_FRAMES * PAGE_SIZE) + 1),
    };

    REQUIRE_FALSE(result.has_value());
    CHECK(result.error() == PageError::OutOfMemory);
    CHECK(region.alloc().free_frames() == K_FRAMES);
    CHECK(region.alloc().allocated_frames() == usize{0});
}

TEST_CASE("take_carve_out of exactly the remaining bytes succeeds and exhausts "
          "the region")
{
    Region region;

    auto const carve{region.alloc().take_carve_out(K_FRAMES * PAGE_SIZE)};
    REQUIRE(carve.has_value());
    CHECK(carve.value().to_u64() == K_START_PHYS);
    CHECK(region.alloc().free_frames() == usize{0});
    CHECK(region.alloc().allocated_frames() == K_FRAMES);

    auto const overrun{region.alloc().alloc_pages(1)};
    REQUIRE_FALSE(overrun.has_value());
    CHECK(overrun.error() == PageError::OutOfMemory);
}

TEST_CASE("free_pages traps")
{
    CHECK(dies_by_signal(
        [] -> void
        {
            (void)BumpAllocator::free_pages(PhysAddr::from_u64(K_START_PHYS),
                                            1);
        }));
}
