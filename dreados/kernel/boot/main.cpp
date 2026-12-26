#include "dreadstd/core/contract.hpp"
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
    using dread::bootgen::base_revision_ok;
    using dread::bootgen::cmdline;
    using dreadstd::txt::printk;
    using dread::bootgen::memmap;
    using dread::bootgen::hhdm_offset;
    using dreados::boot::memory::build_usable_map;
    using dreadstd::core::u64;
    using dreadstd::core::usize;
    using dreadstd::core::Array;
    using dreados::boot::memory::BootRegion;
    using dreados::boot::memory::UsableMap;
    using dreadstd::core::contract_violation;
    using dreadstd::core::Span;
    using dreados::boot::memory::K_USABLE_TYPE;

    serial_init();
    SerialSink sink{};
    printk(sink, "dread: boot ok");

    if (!base_revision_ok(MIN_BASE_REVISION))
    {
        early_exit(EXIT_BOOT_FAILED);
    }

    limine_memmap_response const* const response{memmap()};
    u64 const hhdm{hhdm_offset()};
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

    UsableMap const map{
        build_usable_map(Span<BootRegion const>{regions.data(), region_count}),
    };

    char const* const cmdline_text{cmdline()};
    if (cmdline_text == nullptr || !selects_smoke(as_view(cmdline_text)))
    {
        early_exit(EXIT_BOOT_FAILED);
    }

    printk(sink, "dread: test smoke ok");
    early_exit(EXIT_OK);
}
