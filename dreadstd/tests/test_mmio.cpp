// Tests for dreadstd::io::mmio -- a memory-mapped register accessed through one
// volatile load or store with an ordering chosen at the call.
//
// The one-access property is machine-checked by `check-mmio-codegen` against
// tests/mmio_codegen.cpp, not here: a doctest can observe values but not the
// shape of the emitted access. These cases cover what a value test can see:
// the accepted widths, the refused types, and a round trip through real memory.

#include <dreadstd/core/widths.hpp>
#include <dreadstd/io/mmio.hpp>
#include <dreadstd/sync/atomic.hpp>

#include <doctest/doctest.h>

using dreadstd::io::Mmio;
using dreadstd::io::MmioValue;
using dreadstd::sync::Order;
using dreadstd::core::u16;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;

namespace
{
/// `reg = value` must not compile: the only write is `store`.
template<typename T>
concept ImplicitStore = requires(Mmio<T>& reg, T value) { reg = value; };

/// A handle must not convert to the value it addresses.
template<typename T>
concept ImplicitLoad = requires(Mmio<T> const& reg) { static_cast<T>(reg); };
}  // namespace

// ---------------------------------------------------------------------------
// Compile-time: the widths a device register uses, and nothing else
// ---------------------------------------------------------------------------

static_assert(MmioValue<u8>, "a byte register");
static_assert(MmioValue<u16>, "a half-word register");
static_assert(MmioValue<u32>, "a word register");
static_assert(MmioValue<u64>, "a double-word register");
static_assert(!MmioValue<bool>, "bool is not a register width");
static_assert(!MmioValue<char>, "the character types have no arithmetic here");
static_assert(!MmioValue<float>, "no floating point in the kernel");
static_assert(!MmioValue<void*>, "a pointer is not an integer register");
static_assert(!MmioValue<u8[3]>, "a 3-byte access is not one machine access");

struct Wide
{
    u32 word;
};

static_assert(!MmioValue<Wide>, "a struct would be copied through a temporary");

static_assert(!ImplicitStore<u32>, "the only write is store(value, order)");
static_assert(!ImplicitLoad<u32>, "the only read is load(order)");
static_assert(!ImplicitStore<u8>);
static_assert(!ImplicitLoad<u8>);

// ---------------------------------------------------------------------------
// Runtime: one value through each width
// ---------------------------------------------------------------------------

TEST_CASE("store then load round-trips every width")
{
    SUBCASE("u8")
    {
        u8 storage{};
        Mmio<u8> reg{&storage};
        reg.store(u8{0xA5}, Order::Relaxed);
        CHECK(reg.load(Order::Acquire) == u8{0xA5});
    }

    SUBCASE("u16")
    {
        u16 storage{};
        Mmio<u16> reg{&storage};
        reg.store(u16{0xBEEF}, Order::Release);
        CHECK(reg.load(Order::SeqCst) == u16{0xBEEF});
    }

    SUBCASE("u32")
    {
        u32 storage{};
        Mmio<u32> reg{&storage};
        reg.store(u32{0xDEADBEEF}, Order::SeqCst);
        CHECK(reg.load(Order::Relaxed) == u32{0xDEADBEEF});
    }

    SUBCASE("u64")
    {
        u64 storage{};
        Mmio<u64> reg{&storage};
        reg.store(u64{0x0123456789ABCDEF}, Order::AcqRel);
        CHECK(reg.load(Order::Acquire) == u64{0x0123456789ABCDEF});
    }
}

TEST_CASE("load reads the memory, not a copy taken at construction")
{
    u32 storage{0x11111111};
    Mmio<u32> const reg{&storage};

    CHECK(reg.load(Order::Relaxed) == u32{0x11111111});
    storage = u32{0x22222222};
    CHECK(reg.load(Order::Acquire) == u32{0x22222222});
}

TEST_CASE("store writes the memory the handle addresses")
{
    u32 storage{};
    Mmio<u32> reg{&storage};

    reg.store(u32{0xCAFEF00D}, Order::Release);
    CHECK(storage == u32{0xCAFEF00D});
}

TEST_CASE("copying the handle copies the address, not the register")
{
    u32 storage{7};
    Mmio<u32> first{&storage};
    Mmio<u32> second{first};

    second.store(u32{9}, Order::Relaxed);
    CHECK(first.load(Order::Relaxed) == u32{9});
    CHECK(storage == u32{9});
}

TEST_CASE("from_address builds a handle from the integer address")
{
    using dreadstd::core::usize;
    u32 storage{0x5A5A5A5A};
    auto const address = reinterpret_cast<usize>(&storage);
    Mmio<u32> reg      = Mmio<u32>::from_address(address);

    CHECK(reg.load(Order::Relaxed) == u32{0x5A5A5A5A});
    reg.store(u32{0xA5A5A5A5}, Order::Release);
    CHECK(storage == u32{0xA5A5A5A5});
}
