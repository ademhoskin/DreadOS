// Tests for dreadstd::core::nums -- widths, checked arithmetic, wrapping
// arithmetic.
//
// Every case here is a `static_assert`, not a runtime CHECK, because the whole
// surface is `constexpr` and that is a property worth enforcing: an
// implementation that loses constexpr-ness fails to compile rather than quietly
// becoming a runtime operation.
//
// Written from the numeric slice's agreed boundary table, which it
// records, before the bodies existed. A failure here points at a body, not at
// the test.

#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/widths.hpp>

#include <cstddef>
#include <cstdint>
#include <type_traits>

using dreadstd::core::ArithmeticError;
using dreadstd::core::checked_add;
using dreadstd::core::checked_mul;
using dreadstd::core::checked_sub;
using dreadstd::core::i16;
using dreadstd::core::i32;
using dreadstd::core::i64;
using dreadstd::core::i8;
using dreadstd::core::isize;
using dreadstd::core::u16;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreadstd::core::usize;
using dreadstd::core::wrapping_add;
using dreadstd::core::wrapping_mul;
using dreadstd::core::wrapping_sub;

namespace
{
/// Dependent, so that a constraint failure is a substitution failure rather
/// than a hard error: a `requires`-expression with no template parameter is
/// checked immediately and diagnosed instead of yielding `false`.
template<typename T>
concept AcceptsCheckedAdd = requires(T a, T b) { checked_add(a, b); };
}  // namespace

// ---------------------------------------------------------------------------
// Widths
// ---------------------------------------------------------------------------

static_assert(sizeof(u8) == 1 &&
                  sizeof(u16) == 2 &&
                  sizeof(u32) == 4 &&
                  sizeof(u64) == 8,
              "unsigned widths are exact");
static_assert(sizeof(i8) == 1 &&
                  sizeof(i16) == 2 &&
                  sizeof(i32) == 4 &&
                  sizeof(i64) == 8,
              "signed widths are exact");
static_assert(sizeof(usize) == sizeof(void*),
              "usize is a pointer-sized size type");
static_assert(sizeof(isize) == sizeof(void*),
              "isize is its signed counterpart");

static_assert(std::is_unsigned_v<u8> && std::is_unsigned_v<u64>);
static_assert(std::is_signed_v<i8> && std::is_signed_v<i64>);
static_assert(std::is_unsigned_v<usize>);

// The aliases must be the hosted names, not look-alikes: a distinct type here
// would need a cast at every boundary with the standard library.
static_assert(std::is_same_v<u8, std::uint8_t>);
static_assert(std::is_same_v<i32, std::int32_t>);
static_assert(std::is_same_v<usize, std::size_t>);
static_assert(std::is_same_v<isize, std::ptrdiff_t>);

// ---------------------------------------------------------------------------
// Integer: accepted and rejected types
// ---------------------------------------------------------------------------

static_assert(AcceptsCheckedAdd<u8>);
static_assert(AcceptsCheckedAdd<i64>);
static_assert(AcceptsCheckedAdd<int>);
static_assert(AcceptsCheckedAdd<long long>);

static_assert(!AcceptsCheckedAdd<bool>, "bool has no meaningful arithmetic");
static_assert(!AcceptsCheckedAdd<char>,
              "char's signedness is implementation-defined");
static_assert(!AcceptsCheckedAdd<wchar_t>);
static_assert(!AcceptsCheckedAdd<char8_t>);
static_assert(!AcceptsCheckedAdd<char16_t>);
static_assert(!AcceptsCheckedAdd<char32_t>);
static_assert(!AcceptsCheckedAdd<float>);

// ---------------------------------------------------------------------------
// checked_add
// ---------------------------------------------------------------------------

static_assert(!checked_add<std::int8_t>(127, 1).has_value(),
              "i8 max + 1 overflows");
static_assert(checked_add<std::int8_t>(127, 1).error() ==
              ArithmeticError::Overflow);
static_assert(!checked_add<std::int8_t>(-128, -1).has_value(),
              "i8 min - 1 overflows");
static_assert(!checked_add<std::uint8_t>(255, 1).has_value(),
              "u8 max + 1 overflows");
static_assert(!checked_add<int>(0x7FFFFFFF, 1).has_value(),
              "int max + 1 overflows");

static_assert(*checked_add<std::uint8_t>(0, 0) == 0);
static_assert(*checked_add<std::uint8_t>(1, 2) == 3);
static_assert(*checked_add<std::int8_t>(127, 0) == 127);
static_assert(*checked_add<std::int8_t>(-128, 0) == -128);
static_assert(*checked_add<int>(-5, 10) == 5);

// ---------------------------------------------------------------------------
// checked_sub
// ---------------------------------------------------------------------------

static_assert(!checked_sub<std::uint8_t>(0, 1).has_value(), "u8 underflow");
static_assert(!checked_sub<std::int8_t>(-128, 1).has_value(),
              "i8 min - 1 overflows");
static_assert(!checked_sub<std::int8_t>(0, -128).has_value(),
              "0 - i8 min overflows");

static_assert(*checked_sub<std::uint8_t>(3, 1) == 2);
static_assert(*checked_sub<std::uint8_t>(1, 1) == 0);
static_assert(*checked_sub<std::int8_t>(-128, 0) == -128);
static_assert(*checked_sub<std::int8_t>(-128, -1) == -127);

// ---------------------------------------------------------------------------
// checked_mul
// ---------------------------------------------------------------------------

static_assert(!checked_mul<std::int32_t>(INT32_MIN, -1).has_value(),
              "INT32_MIN * -1 overflows");
static_assert(!checked_mul<std::uint8_t>(16, 16).has_value(),
              "u8 max * 2 overflows");
static_assert(!checked_mul<std::uint8_t>(255, 2).has_value());
static_assert(!checked_mul<int>(46'341, 46'341).has_value(),
              "46341^2 exceeds int");

static_assert(*checked_mul<std::int32_t>(-3, 7) == -21);
static_assert(*checked_mul<std::uint8_t>(15, 17) == 255);
static_assert(*checked_mul<std::uint8_t>(255, 1) == 255);
static_assert(*checked_mul<std::int8_t>(0, -128) == 0);

// ---------------------------------------------------------------------------
// wrapping_add / wrapping_sub / wrapping_mul
// ---------------------------------------------------------------------------

static_assert(wrapping_add<std::uint8_t>(255, 1) == 0, "u8 wraps to 0");
static_assert(wrapping_add<std::int8_t>(127, 1) == -128,
              "signed wrap is the two's-complement result");
static_assert(wrapping_add<std::uint8_t>(200, 100) == 44);

static_assert(wrapping_sub<std::uint8_t>(0, 1) == 255);
static_assert(wrapping_sub<std::int8_t>(-128, 1) == 127);
static_assert(wrapping_sub<std::uint8_t>(5, 5) == 0);

static_assert(wrapping_mul<std::int32_t>(INT32_MIN, -1) == INT32_MIN);
static_assert(wrapping_mul<std::uint8_t>(16, 16) == 0);
static_assert(wrapping_mul<std::uint8_t>(3, 5) == 15);
