// Compile-fail evidence for addr.hpp's refusals.
//
// The address types are defined as much by what they refuse as by what they
// offer: no implicit conversion to or from an integer, no addition of two
// addresses, no scaling, no mixing of two spaces, and no byte arithmetic on a
// frame number. No passing test can prove an expression is rejected -- a TU
// that compiles says nothing about a call that must not -- so this file is
// compiled *expecting failure*. `just ctest` builds it once per guard via the
// CMake loop and treats the compiler's refusal as the pass: `WILL_FAIL` inverts
// the exit status.
//
// Exactly one `CASE_*` macro is defined per test run, so each refusal is proven
// on its own rather than the first one masking the rest. Delete a constraint and
// one of these compiles; ctest then fails.

#include <dreadstd/core/widths.hpp>
#include <dreadstd/mm/addr.hpp>

namespace
{
/// A tag that names no space, so `basic_addr` cannot be instantiated over it.
struct NotASpace
{
};
}  // namespace

auto main() -> int
{
    using dreadstd::mm::BasicAddr;
    using dreadstd::mm::ByteOffset;
    using dreadstd::mm::Pfn;
    using dreadstd::mm::PhysAddr;
    using dreadstd::core::u64;
    using dreadstd::mm::VirtAddr;
#if defined(CASE_ADDR_UNKNOWN_SPACE)
    // The template accepts the four space tags and nothing else.
    return static_cast<int>(BasicAddr<NotASpace>::from_u64(1).to_u64());
#elif defined(CASE_ADDR_IMPLICIT_IN)
    // A raw integer cannot arrive without naming the space.
    PhysAddr address = 4096u;
    return static_cast<int>(address.to_u64());
#elif defined(CASE_ADDR_IMPLICIT_OUT)
    // The only exit is the named accessor.
    u64 raw = PhysAddr::from_u64(1);
    return static_cast<int>(raw);
#elif defined(CASE_ADDR_ADD_ADDR)
    // Two locations do not add.
    auto sum = PhysAddr::from_u64(1) + PhysAddr::from_u64(2);
    return static_cast<int>(sum.to_u64());
#elif defined(CASE_ADDR_SCALE)
    // An address is not a number to multiply.
    auto scaled = PhysAddr::from_u64(1) * 2u;
    return static_cast<int>(scaled.to_u64());
#elif defined(CASE_ADDR_CROSS_SPACE)
    // A virtual address is not a physical one, even with the same value.
    PhysAddr address = VirtAddr::from_u64(0x1000);
    return static_cast<int>(address.to_u64());
#elif defined(CASE_ADDR_CROSS_SPACE_COMPARE)
    // Nor is one comparable with the other.
    return static_cast<int>(PhysAddr::from_u64(1) == VirtAddr::from_u64(1));
#elif defined(CASE_ADDR_OFFSET_ON_LEFT)
    // The displacement goes on the right: a displacement is not a location.
    auto address = ByteOffset::from_u64(8) + PhysAddr::from_u64(0x1000);
    return static_cast<int>(address.to_u64());
#elif defined(CASE_PFN_BYTE_DISPLACE)
    // A frame number is not byte-addressed, so no byte displacement applies.
    auto frame = Pfn::from_u64(1) + ByteOffset::from_u64(8);
    return static_cast<int>(frame.to_u64());
#elif defined(CASE_PFN_DIFFERENCE)
    // A difference of frame numbers is a frame count, not a byte offset.
    auto gap = Pfn::from_u64(4) - Pfn::from_u64(1);
    return static_cast<int>(gap.to_u64());
#else
#error "define exactly one CASE_* macro: this file only exists to fail"
#endif
}
