// Tests for dreadstd::core::endian -- host-to-storage byte-order conversion.
//
// Written from the slice's agreed signatures before
// include/dreadstd/core/endian.hpp existed. A failure here points at a body,
// not at a test.
//
// The expectations are built from `__builtin_bswap16/32/64` and from the host
// order the compiler reports, so they do not repeat the implementation's own
// constants. Almost every case is a `static_assert`: the four functions are
// `constexpr`, and a body that lost that must fail to compile rather than
// quietly become a runtime operation. The runtime cases re-check the same
// expectations and sweep every `u16`, which a `static_assert` table would cost
// more to compile than it is worth.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/endian.hpp>
#include <dreadstd/core/widths.hpp>

#include <doctest/doctest.h>

using dreadstd::core::from_be;
using dreadstd::core::from_le;
using dreadstd::core::to_be;
using dreadstd::core::to_le;
using dreadstd::core::u16;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;

namespace
{
using dreadstd::core::detail::is_same_v;

/// The host order as the compiler reports it, independent of the header.
constexpr bool HOST_IS_LITTLE_ENDIAN{__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__};

/// Unconditional byte reversal, straight from the compiler builtins.
template<typename T> constexpr auto reversed(T value) -> T
{
    if constexpr (sizeof(T) == 1)
    {
        return value;
    }
    else if constexpr (sizeof(T) == 2)
    {
        return static_cast<T>(__builtin_bswap16(static_cast<u16>(value)));
    }
    else if constexpr (sizeof(T) == 4)
    {
        return static_cast<T>(__builtin_bswap32(static_cast<u32>(value)));
    }
    else
    {
        return static_cast<T>(__builtin_bswap64(static_cast<u64>(value)));
    }
}

/// What `to_le` and `from_le` must return: the identity on a little-endian
/// host.
template<typename T> constexpr auto le_expected(T value) -> T
{
    return HOST_IS_LITTLE_ENDIAN ? value : reversed(value);
}

/// What `to_be` and `from_be` must return: the reversal on a little-endian
/// host.
template<typename T> constexpr auto be_expected(T value) -> T
{
    return HOST_IS_LITTLE_ENDIAN ? reversed(value) : value;
}

/// Covers 0, 1 and the per-width maximum through all four functions.
template<typename T> constexpr auto endpoints_hold() -> bool
{
    constexpr T zero{0};
    constexpr T one{1};
    constexpr T max{static_cast<T>(~T{0})};
    return to_le(zero) == le_expected(zero) &&
           to_le(one) == le_expected(one) &&
           to_le(max) == le_expected(max) &&
           from_le(zero) == le_expected(zero) &&
           from_le(one) == le_expected(one) &&
           from_le(max) == le_expected(max) &&
           to_be(zero) == be_expected(zero) &&
           to_be(one) == be_expected(one) &&
           to_be(max) == be_expected(max) &&
           from_be(zero) == be_expected(zero) &&
           from_be(one) == be_expected(one) &&
           from_be(max) == be_expected(max);
}

/// Every function returns its argument's own type, with no widening.
template<typename T>
inline constexpr bool returns_same_type_v{
    is_same_v<decltype(to_le(T{})), T> &&
    is_same_v<decltype(from_le(T{})), T> &&
    is_same_v<decltype(to_be(T{})), T> &&
    is_same_v<decltype(from_be(T{})), T>};
}  // namespace

// ---------------------------------------------------------------------------
// The host order, read straight from the compiler
// ---------------------------------------------------------------------------

// A little-endian host must leave `to_le` alone and reverse for `to_be`; a
// big-endian host is the mirror image. The guard keeps the assertion meaningful
// on whichever host compiles the test instead of assuming x86-64.
static_assert(!HOST_IS_LITTLE_ENDIAN ||
              to_le(u32{0x01020304}) == u32{0x01020304});
static_assert(!HOST_IS_LITTLE_ENDIAN ||
              from_le(u32{0x01020304}) == u32{0x01020304});
static_assert(!HOST_IS_LITTLE_ENDIAN ||
              to_be(u32{0x01020304}) == u32{0x04030201});
static_assert(!HOST_IS_LITTLE_ENDIAN ||
              from_be(u32{0x01020304}) == u32{0x04030201});
static_assert(HOST_IS_LITTLE_ENDIAN ||
              to_be(u32{0x01020304}) == u32{0x01020304});
static_assert(HOST_IS_LITTLE_ENDIAN ||
              from_be(u32{0x01020304}) == u32{0x01020304});
static_assert(HOST_IS_LITTLE_ENDIAN ||
              to_le(u32{0x01020304}) == u32{0x04030201});

// Every width compared against the builtin that spells its reversal, at a value
// whose bytes are all distinct where the width allows it.
static_assert(!HOST_IS_LITTLE_ENDIAN ||
              to_be(u16{0x1234}) ==
                  static_cast<u16>(__builtin_bswap16(0x1234)));
static_assert(!HOST_IS_LITTLE_ENDIAN ||
              to_be(u32{0x12345678}) ==
                  static_cast<u32>(__builtin_bswap32(0x12345678u)));
static_assert(!HOST_IS_LITTLE_ENDIAN ||
              to_be(u64{0x123456789ABCDEF0}) ==
                  static_cast<u64>(__builtin_bswap64(0x123456789ABCDEF0ull)));
static_assert(!HOST_IS_LITTLE_ENDIAN ||
              from_be(u16{0x1234}) ==
                  static_cast<u16>(__builtin_bswap16(0x1234)));
static_assert(!HOST_IS_LITTLE_ENDIAN ||
              from_be(u32{0x12345678}) ==
                  static_cast<u32>(__builtin_bswap32(0x12345678u)));
static_assert(!HOST_IS_LITTLE_ENDIAN ||
              from_be(u64{0x123456789ABCDEF0}) ==
                  static_cast<u64>(__builtin_bswap64(0x123456789ABCDEF0ull)));

// ---------------------------------------------------------------------------
// 0, 1 and the per-width maximum, at every width
// ---------------------------------------------------------------------------

static_assert(endpoints_hold<u8>(), "u8 endpoints through all four functions");
static_assert(endpoints_hold<u16>(),
              "u16 endpoints through all four functions");
static_assert(endpoints_hold<u32>(),
              "u32 endpoints through all four functions");
static_assert(endpoints_hold<u64>(),
              "u64 endpoints through all four functions");

// Each function is directly usable in a `static_assert`, not merely through the
// helper above.
static_assert(to_le(u16{0}) == u16{0});
static_assert(from_le(u16{1}) == le_expected(u16{1}));
static_assert(to_be(u16{0xFFFF}) == be_expected(u16{0xFFFF}));
static_assert(from_be(u16{0xFFFF}) == be_expected(u16{0xFFFF}));

// ---------------------------------------------------------------------------
// The constraint: unsigned integers only
// ---------------------------------------------------------------------------

// Asked through a dependent `T`, not a concrete argument: a constrained call
// that fails with concrete arguments is a hard error in clang, while the same
// call through a template parameter is the substitution failure a
// `requires`-expression turns into `false`.
template<typename T>
inline constexpr bool accepts_to_le{requires { to_le(T{}); }};
template<typename T>
inline constexpr bool accepts_from_le{requires { from_le(T{}); }};
template<typename T>
inline constexpr bool accepts_to_be{requires { to_be(T{}); }};
template<typename T>
inline constexpr bool accepts_from_be{requires { from_be(T{}); }};

static_assert(accepts_to_le<u8> &&
              accepts_to_le<u16> &&
              accepts_to_le<u32> &&
              accepts_to_le<u64>);
static_assert(accepts_from_le<u8> &&
              accepts_from_le<u16> &&
              accepts_from_le<u32> &&
              accepts_from_le<u64>);
static_assert(accepts_to_be<u8> &&
              accepts_to_be<u16> &&
              accepts_to_be<u32> &&
              accepts_to_be<u64>);
static_assert(accepts_from_be<u8> &&
              accepts_from_be<u16> &&
              accepts_from_be<u32> &&
              accepts_from_be<u64>);
static_assert(!accepts_to_le<int> &&
              !accepts_to_le<bool> &&
              !accepts_to_le<char> &&
              !accepts_to_le<char16_t>);
static_assert(!accepts_from_le<int> &&
              !accepts_from_le<bool> &&
              !accepts_from_le<char>);
static_assert(!accepts_to_be<int> &&
              !accepts_to_be<bool> &&
              !accepts_to_be<char>);
static_assert(!accepts_from_be<int> &&
              !accepts_from_be<bool> &&
              !accepts_from_be<char>);

// And the type of the result is the type of the argument at every width.
static_assert(returns_same_type_v<u8> &&
              returns_same_type_v<u16> &&
              returns_same_type_v<u32> &&
              returns_same_type_v<u64>);

// ---------------------------------------------------------------------------
// Runtime: every u16, and the endpoint table for the wider widths
// ---------------------------------------------------------------------------

TEST_CASE("every u16 converts as the compiler's reversal says")
{
    u32 failures{0};
    for (u32 raw{0}; raw <= 0xFFFFu; ++raw)
    {
        auto const value{static_cast<u16>(raw)};
        if (to_le(value) != le_expected(value) ||
            from_le(value) != le_expected(value) ||
            to_be(value) != be_expected(value) ||
            from_be(value) != be_expected(value))
        {
            ++failures;
        }
    }
    CHECK(failures == 0);
}

TEST_CASE("zero, one and the maximum convert at every width")
{
    CHECK(endpoints_hold<u8>());
    CHECK(endpoints_hold<u16>());
    CHECK(endpoints_hold<u32>());
    CHECK(endpoints_hold<u64>());
}
