// One-access proof for Mmio.
//
// `Mmio<T>::load` must be one volatile read and `Mmio<T>::store` one volatile
// write, whatever the ordering. At -O0 the member bodies are emitted out of
// line, so each body can be inspected on its own; `check-mmio-codegen` asserts
// that every `Mmio<T>::load`/`store` body in this object contains exactly one
// memory access that is not a frame-relative spill, and that the object has no
// undefined symbol and no libatomic dispatcher.
//
// A probe per width and per ordering position, because a body added without one
// is a body whose emitted form nobody looked at. The probes are never called;
// they exist to be compiled and disassembled.

#include <dreadstd/core/widths.hpp>
#include <dreadstd/io/mmio.hpp>
#include <dreadstd/sync/atomic.hpp>

using dreadstd::io::Mmio;
using dreadstd::sync::Order;
using dreadstd::core::u16;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;

extern "C" auto probe_mmio_load_u8(Mmio<u8> const& reg) -> u8
{
    return reg.load(Order::Relaxed);
}

extern "C" auto probe_mmio_load_u16(Mmio<u16> const& reg) -> u16
{
    return reg.load(Order::Acquire);
}

extern "C" auto probe_mmio_load_u32(Mmio<u32> const& reg) -> u32
{
    return reg.load(Order::SeqCst);
}

extern "C" auto probe_mmio_load_u64(Mmio<u64> const& reg) -> u64
{
    return reg.load(Order::Acquire);
}

extern "C" auto probe_mmio_store_u8(Mmio<u8>& reg, u8 value) -> void
{
    reg.store(value, Order::Relaxed);
}

extern "C" auto probe_mmio_store_u16(Mmio<u16>& reg, u16 value) -> void
{
    reg.store(value, Order::Release);
}

extern "C" auto probe_mmio_store_u32(Mmio<u32>& reg, u32 value) -> void
{
    reg.store(value, Order::SeqCst);
}

extern "C" auto probe_mmio_store_u64(Mmio<u64>& reg, u64 value) -> void
{
    reg.store(value, Order::Release);
}

extern "C" auto probe_mmio_from_address(u32* address) -> u32
{
    using dreadstd::core::usize;

    return Mmio<u32>::from_address(reinterpret_cast<usize>(address))
        .load(Order::Acquire);
}
