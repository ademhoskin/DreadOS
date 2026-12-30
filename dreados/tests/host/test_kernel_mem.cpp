// Tests for dreados::mm::KernelMemory -- the kernel's persistent page
// allocator wrapper.
//
// The cases are derived from the class contract: init builds the allocator
// over a usable map, every handed-out frame is aligned and zeroed, live frames
// are disjoint, use before init traps, view_hhdm_base exposes the base, and the
// kernel_memory() singleton forwards the free entry points.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "death.hpp"
#include "kernel/boot/mm/memmap.hpp"
#include "kernel/mm/kernel_mem.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <doctest/doctest.h>
#include <dreadstd/core/align.hpp>
#include <dreadstd/core/byte_cast.hpp>
#include <dreadstd/core/layout.hpp>
#include <type_traits>
#include <utility>
#include <vector>

using dreados::boot::mm::BootRegion;
using dreados::mm::FrameAllocator;
using dreados::mm::KernelMemory;
using dreados::mm::Metadata;
using dreadstd::mm::PAGE_SIZE;
using dreadstd::mm::PhysAddr;
using dreadstd::core::Span;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreados::boot::mm::UsableMap;
using dreadstd::core::usize;

namespace
{
using dreadstd::core::CACHE_LINE;
using dreadstd::mm::PageSource;
using dreadstd::core::Unit;

/// Frames in the fixture's single usable region.
constexpr usize K_FRAMES{8};
/// Bytes in that region.
constexpr u64 K_BYTES{K_FRAMES * PAGE_SIZE};
/// The byte the HHDM stand-in starts as, so an unzeroed handed-out frame fails.
constexpr u8 K_POISON{0xAA};
/// The zero byte every newly handed-out frame must hold.
constexpr u8 K_ZERO{0};
/// Slack bytes added to the backing so the HHDM base can be aligned up.
constexpr usize K_ALIGN_SLACK{CACHE_LINE};

/// @return the fixture's single usable memory-map entry
[[nodiscard]] auto usable_region() -> BootRegion
{
    using dreados::boot::mm::K_USABLE_TYPE;
    return BootRegion{
        .base = u64{0},
        .length = K_BYTES,
        .type = K_USABLE_TYPE,
    };
}

/// @return the highest byte any span in `map` touches
[[nodiscard]] auto highest_end(UsableMap const& map) -> u64
{
    using dreados::mm::UsableRange;
    auto const spans{map.span()};
    if (spans.empty())
    {
        return u64{0};
    }
    UsableRange const& last{spans[spans.size() - 1]};
    return last.start.to_u64() + last.bytes;
}

/// @return whether every byte in `bytes` equals `value`
[[nodiscard]] auto all_bytes_are(Span<u8 const> bytes, u8 value) -> bool
{
    return std::ranges::all_of(bytes,
                               [value](u8 byte) { return byte == value; });
}

/// @return the usable map built from the fixture's single entry
[[nodiscard]] auto usable_map(BootRegion const& entry) -> UsableMap
{
    using dreados::boot::mm::build_usable_map;
    using dreadstd::core::Span;
    using dreadstd::core::usize;
    BootRegion const regions[1]{entry};
    return build_usable_map(Span<BootRegion const>(regions, usize{1}));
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

/// One initialized KernelMemory plus the backing store that stands in for the
/// HHDM mapping.
///
/// The metadata carve sits just past the managed bytes, inside the same backing
/// block, at physical `top`. The HHDM base is cache-line aligned within the
/// backing so the carve, at `m_hhdm + m_top`, is too. The managed bytes are
/// poisoned before `init` runs, so a handed-out frame that is not zeroed fails
/// its assertion; the carve is left zeroed, which `init` fills in.
class System
{
public:
    explicit System(BootRegion const& entry)
        : m_map(usable_map(entry))
        , m_meta(FrameAllocator::metadata_for(m_map.span()))
        , m_top(highest_end(m_map))
        , m_backing(static_cast<usize>(m_top) + m_meta.bytes + K_ALIGN_SLACK,
                    K_ZERO)
        , m_hhdm(align64(m_backing.data()))
    {
        std::memset(m_hhdm, K_POISON, static_cast<usize>(m_top));
        m_mem.init(m_map, PhysAddr::from_u64(m_top), m_hhdm);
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

    /// @return the HHDM base the wrapper was handed
    [[nodiscard]] auto hhdm() noexcept -> u8*
    {
        return m_hhdm;
    }

    /// @return the metadata carve base, at `m_hhdm + m_top`
    [[nodiscard]] auto carve() noexcept -> u8*
    {
        return m_hhdm + m_top;
    }

    [[nodiscard]] auto mem() noexcept -> KernelMemory&
    {
        return m_mem;
    }

private:
    UsableMap m_map{};
    Metadata m_meta{};
    u64 m_top{0};
    std::vector<u8> m_backing;
    u8* m_hhdm;
    KernelMemory m_mem{};
};

/// Allocates `count` one-page frames, checks alignment and distinctness, and
/// paints each with an increasing byte starting at `first`.
[[nodiscard]] auto allocate_painted(System& system,
                                    usize count,
                                    u8 first,
                                    std::vector<PhysAddr>& pages) -> bool
{
    u8 pattern{first};
    for (usize index{0}; index < count; ++index)
    {
        auto const page{system.mem().alloc_pages(usize{1})};
        if (!page.has_value() || page.value().to_u64() % PAGE_SIZE != 0)
        {
            return false;
        }
        for (PhysAddr const earlier : pages)
        {
            if (page.value().to_u64() == earlier.to_u64())
            {
                return false;
            }
        }
        pages.push_back(page.value());
        std::memset(
            system.at(page.value()), static_cast<int>(pattern), PAGE_SIZE);
        pattern = static_cast<u8>(pattern + 1);
    }
    return true;
}

/// @return whether every page still holds the rising pattern `first` onward
[[nodiscard]] auto verify_painted(System& system,
                                  std::vector<PhysAddr> const& pages,
                                  u8 first) -> bool
{
    u8 pattern{first};
    for (PhysAddr const address : pages)
    {
        if (!all_bytes_are(Span<u8 const>(system.at(address), PAGE_SIZE),
                           pattern))
        {
            return false;
        }
        pattern = static_cast<u8>(pattern + 1);
    }
    return true;
}

/// Frees every page and checks each frame is zeroed afterwards.
[[nodiscard]] auto free_all_zeroed(System& system,
                                   std::vector<PhysAddr> const& pages) -> bool
{
    for (PhysAddr const address : pages)
    {
        system.mem().free_pages(address, usize{1});
        if (!all_bytes_are(Span<u8 const>(system.at(address), PAGE_SIZE),
                           K_ZERO))
        {
            return false;
        }
    }
    return true;
}

static_assert(PageSource<KernelMemory>,
              "KernelMemory is a dreadstd page source");
static_assert(std::is_same_v<decltype(std::declval<KernelMemory&>().free_pages(
                                 std::declval<PhysAddr>(), usize{0})),
                             Unit>,
              "free_pages reports a value-less success, per PageSource");
} // namespace

TEST_CASE("after init alloc_pages returns aligned zeroed pages")
{
    BootRegion const entry{usable_region()};
    System system{entry};
    CHECK(reinterpret_cast<std::uintptr_t>(system.carve()) % CACHE_LINE == 0U);

    auto const page{system.mem().alloc_pages(usize{1})};
    REQUIRE(page.has_value());
    CHECK(page.value().to_u64() % PAGE_SIZE == 0);
    CHECK(all_bytes_are(Span<u8 const>(system.at(page.value()), PAGE_SIZE),
                        K_ZERO));

    std::memset(system.at(page.value()), 0x5A, PAGE_SIZE);
    system.mem().free_pages(page.value(), usize{1});
    CHECK(all_bytes_are(Span<u8 const>(system.at(page.value()), PAGE_SIZE),
                        K_ZERO));

    auto const again{system.mem().alloc_pages(usize{1})};
    REQUIRE(again.has_value());
    CHECK(again.value().to_u64() % PAGE_SIZE == 0);
    CHECK(all_bytes_are(Span<u8 const>(system.at(again.value()), PAGE_SIZE),
                        K_ZERO));
}

TEST_CASE("live allocations are distinct and their bytes survive until free")
{
    BootRegion const entry{usable_region()};
    System system{entry};
    std::vector<PhysAddr> pages;
    pages.reserve(4);

    REQUIRE(allocate_painted(system, usize{4}, u8{1}, pages));
    CHECK(verify_painted(system, pages, u8{1}));
    CHECK(free_all_zeroed(system, pages));
}

TEST_CASE("alloc_pages and free_pages before init trap")
{
    using dreadstd_test::dies_by_signal;
    CHECK(dies_by_signal(
        [] -> void
        {
            KernelMemory memory{};
            (void)memory.alloc_pages(usize{1});
        }));
    CHECK(dies_by_signal(
        [] -> void
        {
            KernelMemory memory{};
            memory.free_pages(PhysAddr{}, usize{1});
        }));
}

TEST_CASE("view_hhdm_base is null before init and the base after")
{
    KernelMemory fresh{};
    CHECK(fresh.view_hhdm_base() == nullptr);

    BootRegion const entry{usable_region()};
    System system{entry};
    CHECK(system.mem().view_hhdm_base() == system.hhdm());
    CHECK(system.mem().view_hhdm_base() != nullptr);
}

TEST_CASE("kernel_memory singleton forwards to the free entry points")
{
    using dreados::mm::alloc_pages;
    using dreados::boot::mm::build_usable_map;
    using dreados::mm::free_pages;
    using dreados::mm::kernel_memory;
    static std::vector<u8> backing;
    static UsableMap map{};
    BootRegion const entry{usable_region()};
    map = build_usable_map(Span<BootRegion const>(&entry, usize{1}));
    Metadata const meta{FrameAllocator::metadata_for(map.span())};
    u64 const top{highest_end(map)};
    backing.assign(static_cast<usize>(top) + meta.bytes + K_ALIGN_SLACK,
                   K_ZERO);
    u8* const hhdm{align64(backing.data())};
    std::memset(hhdm, K_POISON, static_cast<usize>(top));

    KernelMemory& memory{kernel_memory()};
    memory.init(map, PhysAddr::from_u64(top), hhdm);
    CHECK(&kernel_memory() == &memory);
    CHECK(memory.view_hhdm_base() == hhdm);

    auto const page{alloc_pages(usize{1})};
    REQUIRE(page.has_value());
    CHECK(page.value().to_u64() % PAGE_SIZE == 0);
    CHECK(all_bytes_are(Span<u8 const>(hhdm + page.value().to_u64(), PAGE_SIZE),
                        K_ZERO));

    std::memset(hhdm + page.value().to_u64(), 0x5A, PAGE_SIZE);
    free_pages(page.value(), usize{1});
    CHECK(all_bytes_are(Span<u8 const>(hhdm + page.value().to_u64(), PAGE_SIZE),
                        K_ZERO));

    auto const again{alloc_pages(usize{1})};
    REQUIRE(again.has_value());
    CHECK(again.value().to_u64() % PAGE_SIZE == 0);
    CHECK(all_bytes_are(
        Span<u8 const>(hhdm + again.value().to_u64(), PAGE_SIZE), K_ZERO));
    free_pages(again.value(), usize{1});
}
