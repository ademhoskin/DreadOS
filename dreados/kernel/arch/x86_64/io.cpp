#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/platform.hpp>
#include <dreadstd/core/widths.hpp>

using dreadstd::core::u32;
using dreadstd::core::u8;
using dreadstd::core::Unit;

namespace
{
using dreadstd::core::u16;

/// A 16550 register address, distinct from a data byte so the two cannot be
/// swapped.
struct Port
{
    u16 address;
};

/// COM1 base address and register offsets, from the 16550 datasheet.
constexpr u16 COM1_BASE_ADDRESS{0x3f8};
constexpr u16 REG_THR_DLL{0}; // transmitter holding / divisor latch low
constexpr u16 REG_IER_DLM{1}; // interrupt enable / divisor latch high
constexpr u16 REG_FCR{2};     // FIFO control
constexpr u16 REG_LCR{3};     // line control
constexpr u16 REG_MCR{4};     // modem control
constexpr u16 REG_LSR{5};     // line status

/// Values written by serial_init: 38400 baud, 8N1, FIFOs on, DTR/RTS asserted.
constexpr u8 IER_INTERRUPTS_OFF{0x00};
constexpr u8 LCR_DLAB{0x80};
constexpr u8 LCR_8N1{0x03};
constexpr u8 DIVISOR_LOW_38400{0x03};
constexpr u8 DIVISOR_HIGH{0x00};
constexpr u8 FCR_ENABLE_CLEAR{0xc7};
constexpr u8 MCR_DTR_RTS_OUT2{0x0b};
constexpr u8 LSR_THR_EMPTY{0x20};

/// QEMU isa-debug-exit: a write of code here exits with status (code << 1) | 1.
constexpr u16 DEBUG_EXIT_PORT{0xf4};

constexpr auto com1(u16 offset) -> Port
{
    return Port{.address = static_cast<u16>(COM1_BASE_ADDRESS + offset)};
}

inline auto outb(Port port, u8 value) noexcept -> Unit
{
    __asm__ volatile("out dx, al" : : "a"(value), "d"(port.address));
    return Unit{};
}

inline u8 inb(Port port)
{
    u8 value{};
    __asm__ volatile("in al, dx" : "=a"(value) : "d"(port.address));
    return value;
}

inline auto outl(Port port, u32 value) noexcept -> Unit
{
    __asm__ volatile("out dx, eax" : : "a"(value), "d"(port.address));
    return Unit{};
}
} // namespace

extern "C" auto serial_init() noexcept -> Unit
{
    outb(com1(REG_IER_DLM), IER_INTERRUPTS_OFF);
    outb(com1(REG_LCR), LCR_DLAB);
    outb(com1(REG_THR_DLL), DIVISOR_LOW_38400);
    outb(com1(REG_IER_DLM), DIVISOR_HIGH);
    outb(com1(REG_LCR), LCR_8N1);
    outb(com1(REG_FCR), FCR_ENABLE_CLEAR);
    outb(com1(REG_MCR), MCR_DTR_RTS_OUT2);
    return Unit{};
}

extern "C" auto serial_putc(u8 byte) noexcept -> Unit
{
    while ((inb(com1(REG_LSR)) & LSR_THR_EMPTY) == 0)
    {
    }
    outb(com1(REG_THR_DLL), byte);
    return Unit{};
}

namespace dreadstd::core::platform
{
// noinline: the loop carries a local asm label, and inlining this function
// would emit a second copy of that label in the same object.
[[noreturn]] [[gnu::noinline]] auto halt() noexcept -> Unit
{
    /* One volatile asm statement, not a C++ loop: [intro.progress] permits an
     * implementation to assume a loop with no volatile access and no atomic
     * operation terminates, and returning from a [[noreturn]] function is UB.
     * The blob never returns, so dreadstd::core::unreachable() is intent, not a
     * path. */
    __asm__ volatile(".Lhalt_loop:\n\t"
                     "cli\n\t"
                     "hlt\n\t"
                     "jmp .Lhalt_loop");
    unreachable();
}
} // namespace dreadstd::core::platform

extern "C" [[noreturn]] void early_exit(u32 code)
{
    using dreadstd::core::platform::halt;

    outl(Port{.address = DEBUG_EXIT_PORT}, code);
    halt();
}
