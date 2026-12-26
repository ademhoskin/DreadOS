#include "dreadstd/core/align.hpp"
#include "dreadstd/core/byte_cast.hpp"
#include "dreadstd/core/contract.hpp"
#include "dreadstd/mm/pages.hpp"
#include "kernel/boot/mm/bump_alloc.hpp"
#include "kernel/mm/page_alloc.hpp"
#include "limine.h"

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/str_view.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/txt/format.hpp>
#include <kernel/boot/mm/memmap.hpp>
#include <kernel/gen/limine_requests.hpp>

using dreadstd::core::StrView;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::Unit;

namespace
{
/// Revision 4 has different HHDM and RSDP semantics, so below 5 is unknown.
constexpr u64 MIN_BASE_REVISION{5};
/// 64 KiB, matching the stack arch/x86_64/entry.S switches to.
constexpr u64 BOOT_STACK_SIZE{64UL * 1024UL};
/// isa-debug-exit codes (README.md).
constexpr u32 EXIT_OK{0};
constexpr u32 EXIT_BOOT_FAILED{2};
/// The only test M0 implements.
constexpr StrView SMOKE_TEST{"test=smoke"};
} // namespace

extern "C"
{
    alignas(16) char boot_stack[BOOT_STACK_SIZE];
    u64 boot_bss_sentinel{0};

    [[noreturn]] void early_exit(u32 code);
    auto serial_init() noexcept -> Unit;
    auto serial_putc(char byte) noexcept -> Unit;
} // extern "C"

/// The trap the generated accessors call when a required response is missing.
extern "C" [[noreturn]] void boot_failed()
{
    early_exit(EXIT_BOOT_FAILED);
}

namespace
{
using dreadstd::txt::Sink;
using dreadstd::core::usize;

/// The console seam: one byte per call, no allocation, no formatting.
struct SerialSink
{
    static auto write(StrView text) noexcept -> Unit
    {
        for (auto const byte : text)
        {
            serial_putc(static_cast<char>(byte));
        }
        return Unit{};
    }
};

static_assert(Sink<SerialSink>);

auto as_view(const char* text) -> StrView
{
    usize length{0};
    while (text[length] != '\0')
    {
        ++length;
    }
    return StrView{text, length};
}

/// True when the command line selects the smoke test. Missing, empty and
/// unrecognised test= all return false; the caller exits 2 for every one.
auto selects_smoke(StrView cmdline) -> bool
{
    char const* const start{cmdline.data()};
    char const* const last{start + cmdline.size()};
    for (char const* first{start}; first != last;)
    {
        char const* token_last{first};
        while (token_last != last && *token_last != ' ')
        {
            ++token_last;
        }
        StrView const token{first, static_cast<usize>(token_last - first)};
        if (token == SMOKE_TEST)
        {
            return true;
        }
        first = token_last == last ? last : token_last + 1;
    }
    return false;
}
} // namespace

extern "C" [[noreturn]] void kmain()
{
    using dreadstd::core::align_up;
    using dreadstd::core::Array;
    using dreados::bootgen::base_revision_ok;
    using dreados::boot::memory::BootRegion;
    using dreados::boot::memory::build_usable_map;
    using dreados::boot::memory::BumpAllocator;
    using dreados::bootgen::cmdline;
    using dreadstd::core::contract_violation;
    using dreados::boot::memory::exclude;
    using dreados::mm::FrameAllocator;
    using dreadstd::core::from_address;
    using dreados::bootgen::hhdm_offset;
    using dreadstd::core::is_aligned;
    using dreados::boot::memory::K_USABLE_TYPE;
    using dreados::bootgen::memmap;
    using dreados::mm::Metadata;
    using dreadstd::mm::PAGE_SIZE;
    using dreadstd::txt::printk;
    using dreadstd::core::Span;
    using dreadstd::core::u8;
    using dreados::boot::memory::UsableMap;
    using dreados::mm::UsableRange;

    serial_init();
    SerialSink sink{};
    printk(sink, "dread: boot ok");

    if (!base_revision_ok(MIN_BASE_REVISION))
    {
        early_exit(EXIT_BOOT_FAILED);
    }

    limine_memmap_response const* const response{memmap()};
    constexpr usize K_MAX_BOOT_REGIONS{256};
    Array<BootRegion, K_MAX_BOOT_REGIONS> regions{};
    usize region_count{};

    for (usize index{0}; index < response->entry_count; ++index)
    {
        auto const* const entry{response->entries[index]};
        if (entry->type != K_USABLE_TYPE)
        {
            continue;
        }

        if (region_count == K_MAX_BOOT_REGIONS)
        {
            contract_violation();
        }

        regions[region_count] = BootRegion{
            .base = entry->base,
            .length = entry->length,
            .type = entry->type,
        };
        ++region_count;
    }

    UsableMap map{
        build_usable_map(Span<BootRegion const>{regions.data(), region_count}),
    };

    u8* const hhdm{from_address<u8>(u64{hhdm_offset()})};
    Metadata const meta{FrameAllocator::metadata_for(map.span())};
    usize const carve_bytes{align_up<PAGE_SIZE>(meta.bytes)};

    UsableRange const* chosen{nullptr};
    for (UsableRange const& range : map.span())
    {
        if (range.bytes >= carve_bytes)
        {
            chosen = &range;
            break;
        }
    }

    if (chosen == nullptr)
    {
        early_exit(EXIT_BOOT_FAILED);
    }

    auto bump{
        BumpAllocator::over(chosen->start, chosen->bytes / PAGE_SIZE, hhdm),
    };

    auto const carved{bump.take_carve_out(meta.bytes)};
    if (!carved.has_value())
    {
        early_exit(EXIT_BOOT_FAILED);
    }

    usize const consumed{bump.allocated_frames() * PAGE_SIZE};
    exclude(map, chosen->start, consumed);

    if (map.span().empty())
    {
        early_exit(EXIT_BOOT_FAILED);
    }
    printk(sink, "dread: memmap ok");

    FrameAllocator allocator{
        FrameAllocator::init(carved.value(), map.span(), hhdm),
    };
    auto const allocated{allocator.alloc_pages(usize{1})};
    if (!allocated.has_value() ||
        !is_aligned<PAGE_SIZE>(allocated.value().to_u64()))
    {
        early_exit(EXIT_BOOT_FAILED);
    }
    allocator.free_pages(allocated.value(), usize{1});
    printk(sink, "dread: mm init ok");

    char const* const cmdline_text{cmdline()};
    if (cmdline_text == nullptr || !selects_smoke(as_view(cmdline_text)))
    {
        early_exit(EXIT_BOOT_FAILED);
    }

    printk(sink, "dread: test smoke ok");
    early_exit(EXIT_OK);
}
