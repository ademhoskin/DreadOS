#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/str_view.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/txt/format.hpp>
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

    serial_init();
    SerialSink sink{};
    printk(sink, "dread: boot ok");

    if (!base_revision_ok(MIN_BASE_REVISION))
    {
        early_exit(EXIT_BOOT_FAILED);
    }

    char const* const cmdline_text{cmdline()};
    if (cmdline_text == nullptr || !selects_smoke(as_view(cmdline_text)))
    {
        early_exit(EXIT_BOOT_FAILED);
    }

    printk(sink, "dread: test smoke ok");
    early_exit(EXIT_OK);
}
