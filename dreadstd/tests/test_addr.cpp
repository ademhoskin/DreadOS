// Tests for dreadstd::mm::addr -- typed addresses and byte displacements.
//
// Written from the slice's agreed signatures before
// include/dreadstd/mm/addr.hpp existed. A failure here points at a body or a
// constraint, not at the test.
//
// The positive surface is almost entirely `static_assert`s: every member is
// `constexpr`, and an implementation that loses that should fail to compile
// instead of quietly becoming a runtime operation. The negative surface -- what
// must NOT compile, which is most of this header's value -- lives in
// tests/compile_fail/addr_refusals.cpp, because a passing test can never prove
// that an expression is rejected.

#include <dreadstd/core/widths.hpp>
#include <dreadstd/mm/addr.hpp>

#include <type_traits>

#include <doctest/doctest.h>

using dreadstd::mm::BasicAddr;
using dreadstd::mm::ByteOffset;
using dreadstd::mm::FrameSpace;
using dreadstd::mm::OffsetSpace;
using dreadstd::mm::Pfn;
using dreadstd::mm::PhysAddr;
using dreadstd::mm::PhysSpace;
using dreadstd::core::u64;
using dreadstd::mm::VirtAddr;
using dreadstd::mm::VirtSpace;

namespace
{
constexpr u64 MAX_U64{~u64{}};
}  // namespace

// ---------------------------------------------------------------------------
// One template, four distinct types
// ---------------------------------------------------------------------------

static_assert(!std::is_same_v<PhysAddr, VirtAddr>,
              "a physical address is not a virtual one");
static_assert(!std::is_same_v<PhysAddr, ByteOffset>,
              "a location is not a displacement");
static_assert(!std::is_same_v<VirtAddr, Pfn>,
              "a virtual address is not a frame number");
static_assert(!std::is_same_v<ByteOffset, Pfn>,
              "a displacement is not a frame number");
static_assert(std::is_same_v<PhysAddr, BasicAddr<PhysSpace>>,
              "the alias names the template");
static_assert(std::is_same_v<Pfn, BasicAddr<FrameSpace>>,
              "the alias names the template");
static_assert(!std::is_same_v<PhysSpace, VirtSpace>,
              "the tags are four distinct types");
static_assert(!std::is_same_v<OffsetSpace, FrameSpace>,
              "the tags are four distinct types");

// ---------------------------------------------------------------------------
// Layout: exactly the word it stores
// ---------------------------------------------------------------------------

static_assert(sizeof(PhysAddr) == sizeof(u64), "an address is one word");
static_assert(sizeof(VirtAddr) == sizeof(u64), "an address is one word");
static_assert(sizeof(ByteOffset) == sizeof(u64), "a displacement is one word");
static_assert(sizeof(Pfn) == sizeof(u64), "a frame number is one word");
static_assert(alignof(PhysAddr) == alignof(u64), "no alignment added");
static_assert(std::is_trivially_copyable_v<PhysAddr>, "an address is a value");
static_assert(std::is_trivially_copyable_v<Pfn>, "a frame number is a value");
static_assert(std::is_default_constructible_v<PhysAddr>,
              "default construction is available");

// ---------------------------------------------------------------------------
// No implicit conversion in either direction
// ---------------------------------------------------------------------------

static_assert(!std::is_convertible_v<u64, PhysAddr>,
              "an integer does not become an address");
static_assert(!std::is_convertible_v<u64, Pfn>,
              "an integer does not become a frame number");
static_assert(!std::is_convertible_v<PhysAddr, u64>,
              "an address does not become an integer");
static_assert(!std::is_constructible_v<PhysAddr, u64>,
              "nor is there an explicit constructor");
static_assert(!std::is_convertible_v<VirtAddr, PhysAddr>,
              "no conversion between spaces");

// ---------------------------------------------------------------------------
// from_u64 / to_u64
// ---------------------------------------------------------------------------

static_assert(PhysAddr{}.to_u64() == 0,
              "default construction is the zero of the space");
static_assert(Pfn{}.to_u64() == 0, "default construction is frame zero");
static_assert(PhysAddr::from_u64(0).to_u64() == 0,
              "zero survives the round trip");
static_assert(PhysAddr::from_u64(1).to_u64() == 1,
              "one survives the round trip");
static_assert(PhysAddr::from_u64(0x0000'FFFF'FFFF'F000).to_u64() ==
                  0x0000'FFFF'FFFF'F000,
              "a canonical 48-bit address survives");
static_assert(PhysAddr::from_u64(MAX_U64).to_u64() == MAX_U64,
              "the top of the range survives");
static_assert(VirtAddr::from_u64(MAX_U64).to_u64() == MAX_U64,
              "the top of the range survives");
static_assert(ByteOffset::from_u64(MAX_U64).to_u64() == MAX_U64,
              "the top of the range survives");
// A frame number is stored as the number, not as a byte address: `from_u64(3)`
// is the fourth frame whatever the page size is.
static_assert(Pfn::from_u64(3).to_u64() == 3, "Pfn holds a frame number");

// ---------------------------------------------------------------------------
// Displacement: address +/- ByteOffset, same space back
// ---------------------------------------------------------------------------

constexpr PhysAddr BASE{PhysAddr::from_u64(0x1000)};
constexpr ByteOffset PAGE{ByteOffset::from_u64(0x1000)};

static_assert(std::is_same_v<decltype(BASE + PAGE), PhysAddr>,
              "displacement preserves the space");
static_assert((BASE + PAGE).to_u64() == 0x2000, "one page forward");
static_assert((BASE - PAGE).to_u64() == 0x0, "one page back");
static_assert((BASE + ByteOffset::from_u64(0)).to_u64() == 0x1000,
              "a zero displacement");
static_assert((VirtAddr::from_u64(64) - ByteOffset::from_u64(64)).to_u64() == 0,
              "displacement applies to every byte-addressed space");
// A displacement is itself byte-addressed, so displacements compose.
static_assert(std::is_same_v<decltype(PAGE + PAGE), ByteOffset>,
              "an offset plus an offset");
static_assert((PAGE + PAGE).to_u64() == 0x2000, "an offset plus an offset");

// Wrapping is documented, not detected.
static_assert(
    (PhysAddr::from_u64(MAX_U64) + ByteOffset::from_u64(1)).to_u64() == 0,
    "forward past the top wraps");
static_assert((PhysAddr::from_u64(0) - ByteOffset::from_u64(1)).to_u64() ==
                  MAX_U64,
              "back past zero wraps");

// ---------------------------------------------------------------------------
// Difference: address - address -> ByteOffset
// ---------------------------------------------------------------------------

static_assert(std::is_same_v<decltype(PhysAddr{} - PhysAddr{}), ByteOffset>,
              "a difference is a displacement");
static_assert(std::is_same_v<decltype(VirtAddr{} - VirtAddr{}), ByteOffset>,
              "a difference is a displacement");
static_assert((PhysAddr::from_u64(0x3000) - PhysAddr::from_u64(0x1000))
                      .to_u64() == 0x2000,
              "a distance is the difference of the stored values");
static_assert(
    (PhysAddr::from_u64(0x1000) - PhysAddr::from_u64(0x1000)).to_u64() == 0,
    "an address is zero bytes from itself");
// `ByteOffset - ByteOffset` is the displacement operator, and its result is
// still a ByteOffset, so the two spellings agree on the type.
static_assert(std::is_same_v<decltype(PAGE - PAGE), ByteOffset>,
              "an offset difference");
static_assert((PAGE - ByteOffset::from_u64(0x800)).to_u64() == 0x800,
              "an offset difference");

// ---------------------------------------------------------------------------
// Comparison: within one space only
// ---------------------------------------------------------------------------

static_assert(PhysAddr::from_u64(1) == PhysAddr::from_u64(1), "equality");
static_assert(PhysAddr::from_u64(1) != PhysAddr::from_u64(2), "inequality");
static_assert(PhysAddr::from_u64(1) < PhysAddr::from_u64(2), "ordering");
static_assert(PhysAddr::from_u64(1) <= PhysAddr::from_u64(1), "ordering");
static_assert(PhysAddr::from_u64(2) > PhysAddr::from_u64(1), "ordering");
static_assert(PhysAddr::from_u64(1) >= PhysAddr::from_u64(1), "ordering");
static_assert(!(PhysAddr::from_u64(2) < PhysAddr::from_u64(1)),
              "ordering is by stored value");
static_assert(Pfn::from_u64(1) < Pfn::from_u64(2),
              "frame numbers are ordered too");

TEST_CASE("addr: the round trip and the displacement hold at run time")
{
    for (u64 value{0}; value < 1024; ++value)
    {
        auto const address{PhysAddr::from_u64(value)};
        CHECK(address.to_u64() == value);
        CHECK((address + ByteOffset::from_u64(2)).to_u64() == value + 2);
        CHECK((address - ByteOffset::from_u64(0)).to_u64() == value);
        CHECK((address - PhysAddr::from_u64(0)).to_u64() == value);
    }
}
