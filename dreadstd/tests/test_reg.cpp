// Tests for dreadstd::io::Field and dreadstd::io::Register -- bit fields of a
// 32-bit register and the read-modify-write built on them.
//
// Field is entirely `constexpr`, so its whole surface is a `static_assert`; a
// body that stopped being constexpr would fail to compile rather than become a
// runtime operation. Register is runtime because it touches memory. The
// out-of-range `encode` path forks through tests/death.hpp: a trap cannot be
// observed in-process.

#include <dreadstd/core/widths.hpp>
#include <dreadstd/io/mmio.hpp>
#include <dreadstd/io/reg.hpp>
#include <dreadstd/sync/atomic.hpp>

#include "death.hpp"
#include <doctest/doctest.h>

using dreadstd::io::Field;
using dreadstd::io::Mmio;
using dreadstd::sync::Order;
using dreadstd::io::Register;
using dreadstd::core::u16;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;

namespace
{
/// Whether `Register<T>` is instantiable at all; the width constraint is a
/// refusal, and a passing case cannot prove a refusal.
template<typename T>
concept IsRegister = requires { typename Register<T>; };
}  // namespace

// ---------------------------------------------------------------------------
// Field: the bounds are template arguments
// ---------------------------------------------------------------------------

static_assert(Field<0, 1>::k_offset == 0 && Field<0, 1>::k_width == 1);
static_assert(Field<31, 1>::k_offset == 31 && Field<31, 1>::k_width == 1);

// `mask` at the two ends of the word, including the full-width case where a
// naive `1u << 32` would be undefined.
static_assert(Field<0, 1>::mask<u32>() == 0x00000001u);
static_assert(Field<7, 1>::mask<u32>() == 0x00000080u);
static_assert(Field<0, 8>::mask<u32>() == 0x000000FFu);
static_assert(Field<8, 8>::mask<u32>() == 0x0000FF00u);
static_assert(Field<24, 8>::mask<u32>() == 0xFF000000u);
static_assert(Field<31, 1>::mask<u32>() == 0x80000000u);
static_assert(Field<0, 32>::mask<u32>() == 0xFFFFFFFFu);

// `extract` is the mask then the shift, right-aligned.
static_assert(Field<0, 8>::extract<u32>(0x12345678u) == 0x78u);
static_assert(Field<8, 8>::extract<u32>(0x12345678u) == 0x56u);
static_assert(Field<16, 8>::extract<u32>(0x12345678u) == 0x34u);
static_assert(Field<24, 8>::extract<u32>(0x12345678u) == 0x12u);
static_assert(Field<31, 1>::extract<u32>(0x80000000u) == 1u);
static_assert(Field<0, 32>::extract<u32>(0xFFFFFFFFu) == 0xFFFFFFFFu);

// `encode` places the field and leaves the rest of the word zero.
static_assert(Field<0, 8>::encode<u32>(0x12u) == 0x00000012u);
static_assert(Field<8, 8>::encode<u32>(0x12u) == 0x00001200u);
static_assert(Field<24, 8>::encode<u32>(0x12u) == 0x12000000u);
static_assert(Field<31, 1>::encode<u32>(1u) == 0x80000000u);
static_assert(Field<0, 32>::encode<u32>(0xFFFFFFFFu) == 0xFFFFFFFFu);

// extract and encode are inverses for every field value.
static_assert(Field<4, 12>::extract<u32>(Field<4, 12>::encode<u32>(0xABC)) ==
              0xABCu);
static_assert(Field<16, 16>::extract<u32>(Field<16, 16>::encode<u32>(0xBEEF)) ==
              0xBEEFu);

// ---------------------------------------------------------------------------
// Register: the word is 32 bits, and only unsigned words exist
// ---------------------------------------------------------------------------

// Every mmio width is a register width: MSRs and page-table entries are 64-bit,
// an APIC register is 32, a device status byte is 8.
static_assert(IsRegister<u8>);
static_assert(IsRegister<u16>);
static_assert(IsRegister<u32>);
static_assert(IsRegister<u64>);
static_assert(!IsRegister<int>, "the register word is unsigned");
static_assert(!IsRegister<bool>, "a bool is not a register width");
static_assert(!IsRegister<unsigned long long*>, "nor is a pointer");

// ---------------------------------------------------------------------------
// Runtime: read, write, and a read-modify-write that preserves other fields
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// The field is word-agnostic: same Field type, four word widths
// ---------------------------------------------------------------------------

static_assert(Field<0, 8>::mask<u8>() == 0xFFu, "a byte field covers the byte");
static_assert(Field<8, 8>::mask<u16>() == 0xFF00u,
              "a byte field in a half word");
static_assert(Field<4, 60>::mask<u64>() == 0xFFFFFFFFFFFFFFF0ull,
              "a 60-bit field");
static_assert(Field<0, 64>::mask<u64>() == 0xFFFFFFFFFFFFFFFFull,
              "a whole-word field: the shift that would be undefined");

static_assert(Field<0, 64>::extract<u64>(0xDEADBEEFCAFEBABEull) ==
              0xDEADBEEFCAFEBABEull);
static_assert(Field<60, 4>::extract<u64>(0xA000000000000000ull) == 0xAu);
static_assert(Field<0, 8>::extract<u8>(0xABu) == 0xABu);
static_assert(Field<4, 4>::extract<u16>(0x00F0u) == 0xFu);

static_assert(Field<60, 4>::encode<u64>(0xAu) == 0xA000000000000000ull);
static_assert(Field<0, 64>::encode<u64>(0xFFFFFFFFFFFFFFFFull) ==
              0xFFFFFFFFFFFFFFFFull);
static_assert(Field<0, 8>::encode<u8>(0x7Fu) == 0x7Fu);

// `fits` is public so a caller can assert the same thing the operations do.
static_assert(Field<0, 8>::fits<u8>());
static_assert(!Field<0, 9>::fits<u8>(), "one bit past the byte");
static_assert(Field<0, 64>::fits<u64>());
static_assert(!Field<0, 64>::fits<u32>(),
              "a 64-bit field needs a 64-bit register");

TEST_CASE("write then read returns the whole word")
{
    u32 storage{};
    Register<u32> reg{Mmio<u32>{&storage}};

    reg.write(u32{0xDEADBEEF}, Order::Relaxed);
    CHECK(storage == u32{0xDEADBEEF});
    CHECK(reg.read(Order::Acquire) == u32{0xDEADBEEF});
}

TEST_CASE("modify replaces one field and keeps the others")
{
    u32 storage{0xFFFF0000};
    Register<u32> reg{Mmio<u32>{&storage}};

    SUBCASE("a low byte")
    {
        reg.modify<Field<0, 8>>(Order::SeqCst, u32{0x12});
        CHECK(storage == u32{0xFFFF0012});
    }

    SUBCASE("a middle byte")
    {
        reg.modify<Field<8, 8>>(Order::SeqCst, u32{0x34});
        CHECK(storage == u32{0xFFFF3400});
    }

    SUBCASE("the top bit")
    {
        reg.modify<Field<31, 1>>(Order::SeqCst, u32{1});
        CHECK(storage == u32{0xFFFF0000});
        reg.modify<Field<31, 1>>(Order::Relaxed, u32{0});
        CHECK(storage == u32{0x7FFF0000});
    }

    SUBCASE("the whole word")
    {
        reg.modify<Field<0, 32>>(Order::Release, u32{0x12345678});
        CHECK(storage == u32{0x12345678});
    }
}

TEST_CASE("modify reads through the same access it writes")
{
    // A field value that must be encoded from the field's own width, not
    // written as the whole word: the untouched byte proves the read happened.
    u32 storage{0xAB000000};
    Register<u32> reg{Mmio<u32>{&storage}};

    reg.modify<Field<8, 8>>(Order::AcqRel, u32{0xCD});

    CHECK(storage == u32{0xAB00CD00});
    CHECK(Field<8, 8>::extract<u32>(reg.read(Order::Relaxed)) == 0xCDu);
}

// ---------------------------------------------------------------------------
// Field::encode refuses a value that does not fit, rather than truncating
// ---------------------------------------------------------------------------

TEST_CASE("encode traps on a value wider than the field")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void { (void)Field<0, 4>::encode<u32>(16u); }));
    CHECK_FALSE(dreadstd_test::dies_by_signal(
        []() -> void { (void)Field<0, 4>::encode<u32>(15u); }));
    CHECK_FALSE(dreadstd_test::dies_by_signal(
        []() -> void { (void)Field<0, 32>::encode<u32>(0xFFFFFFFFu); }));
}
