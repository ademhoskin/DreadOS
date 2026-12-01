// Tests for dreadstd::core::hash -- FNV-1a, XXH64, CRC-32 and CRC-32C over a
// Span.
//
// Every value pinned below is an external known answer, not a number this
// implementation produced: the FNV and CRC tables were checked against the
// published check values, and the XXH64 vectors against `xxhsum -H1` for the
// same bytes. A regression here therefore points at the header, not at a
// self-consistent test.
//
// The compile-time half proves the functions are `constexpr` and constant-fold
// to the vector; the run-time case proves a buffer that was not a literal
// hashes the same way.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/hash.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

#include <doctest/doctest.h>

using dreadstd::core::crc32;
using dreadstd::core::crc32c;
using dreadstd::core::fnv1a_32;
using dreadstd::core::fnv1a_64;
using dreadstd::core::Span;
using dreadstd::core::u8;
using dreadstd::core::usize;
using dreadstd::core::xxh64;

namespace
{
using dreadstd::core::Array;

/// A literal's bytes, without the terminating null.
///
/// `char` may be signed, so each character is cast to `u8` rather than
/// reinterpreted; the hash functions take bytes, and the conversion is the test
/// making that explicit.
///
/// @tparam N the literal's extent, including the null
/// @param text the literal
/// @return its `N - 1` bytes
template<usize N>
constexpr auto bytes_of(char const (&text)[N]) -> Array<u8, N - 1>
{
    Array<u8, N - 1> bytes{};
    for (usize index{0}; index < N - 1; ++index)
    {
        bytes[index] = static_cast<u8>(text[index]);
    }
    return bytes;
}

/// @tparam N the byte count
/// @param bytes the storage
/// @return a read-only view of it
template<usize N>
constexpr auto span_of(Array<u8, N> const& bytes) -> Span<u8 const>
{
    return Span<u8 const>{bytes.data(), bytes.size()};
}

constexpr auto A_TEXT{bytes_of("a")};
constexpr auto ABC_TEXT{bytes_of("abc")};
constexpr auto DIGITS{bytes_of("123456789")};
constexpr auto FOX{bytes_of("The quick brown fox jumps over the lazy dog")};
constexpr auto LONG_TEXT{bytes_of("0123456789abcdefghijklmnopqrstuvwxyzABCD")};

static_assert(A_TEXT.size() == 1);
static_assert(ABC_TEXT.size() == 3);
static_assert(DIGITS.size() == 9);
static_assert(FOX.size() == 43);
static_assert(LONG_TEXT.size() == 40,
              "past one XXH64 stripe, so the stripe loop runs");
}  // namespace

// ---------------------------------------------------------------------------
// FNV-1a: the offset basis is the empty hash, and the published vectors hold.
// ---------------------------------------------------------------------------

static_assert(fnv1a_32(Span<u8 const>{}) == 0x811C9DC5u,
              "FNV-1a 32 of the empty string");
static_assert(fnv1a_64(Span<u8 const>{}) == 0xCBF29CE484222325ull,
              "FNV-1a 64 of the empty string");

static_assert(fnv1a_32(span_of(A_TEXT)) == 0xE40C292Cu, "FNV-1a 32 of \"a\"");
static_assert(fnv1a_32(span_of(ABC_TEXT)) == 0x1A47E90Bu,
              "FNV-1a 32 of \"abc\"");
static_assert(fnv1a_32(span_of(DIGITS)) == 0xBB86B11Cu,
              "FNV-1a 32 of \"123456789\"");
static_assert(fnv1a_32(span_of(FOX)) == 0x048FFF90u,
              "FNV-1a 32 of the pangram");

static_assert(fnv1a_64(span_of(A_TEXT)) == 0xAF63DC4C8601EC8Cull,
              "FNV-1a 64 of \"a\"");
static_assert(fnv1a_64(span_of(ABC_TEXT)) == 0xE71FA2190541574Bull,
              "FNV-1a 64 of \"abc\"");
static_assert(fnv1a_64(span_of(DIGITS)) == 0x06D5573923C6CDFCull,
              "FNV-1a 64 of \"123456789\"");
static_assert(fnv1a_64(span_of(FOX)) == 0xF3F9B7F5E7E47110ull,
              "FNV-1a 64 of the pangram");

// ---------------------------------------------------------------------------
// XXH64: the reference vectors, including the multi-stripe path and a seed.
// ---------------------------------------------------------------------------

static_assert(xxh64(Span<u8 const>{}) == 0xEF46DB3751D8E999ull,
              "XXH64 of the empty string");
static_assert(xxh64(span_of(A_TEXT)) == 0xD24EC4F1A98C6E5Bull,
              "XXH64 of \"a\"");
static_assert(xxh64(span_of(ABC_TEXT)) == 0x44BC2CF5AD770999ull,
              "XXH64 of \"abc\"");
static_assert(xxh64(span_of(DIGITS)) == 0x8CB841DB40E6AE83ull,
              "XXH64 of \"123456789\"");
static_assert(xxh64(span_of(FOX)) == 0x0B242D361FDA71BCull,
              "XXH64 of the pangram");

static_assert(xxh64(span_of(ABC_TEXT), 1u) == 0xBEA9CA8199328908ull,
              "XXH64 of \"abc\" with seed 1");

static_assert(xxh64(span_of(LONG_TEXT)) == 0x1B3CE041C106B50Bull,
              "XXH64 of a 40-byte string: one full stripe, then the tail");
static_assert(xxh64(span_of(LONG_TEXT), 1u) == 0xDE3B635904A663E2ull,
              "the same with a nonzero seed");

// ---------------------------------------------------------------------------
// CRC-32 and CRC-32C: the standard check value for "123456789" is the proof.
// ---------------------------------------------------------------------------

static_assert(crc32(Span<u8 const>{}) == 0u,
              "CRC-32 of nothing, after the final XOR");
static_assert(crc32c(Span<u8 const>{}) == 0u,
              "CRC-32C of nothing, after the final XOR");

static_assert(crc32(span_of(A_TEXT)) == 0xE8B7BE43u, "CRC-32 of \"a\"");
static_assert(crc32(span_of(ABC_TEXT)) == 0x352441C2u, "CRC-32 of \"abc\"");
static_assert(crc32(span_of(DIGITS)) == 0xCBF43926u, "the CRC-32 check value");
static_assert(crc32(span_of(FOX)) == 0x414FA339u, "CRC-32 of the pangram");

static_assert(crc32c(span_of(A_TEXT)) == 0xC1D04330u, "CRC-32C of \"a\"");
static_assert(crc32c(span_of(ABC_TEXT)) == 0x364B3FB7u, "CRC-32C of \"abc\"");
static_assert(crc32c(span_of(DIGITS)) == 0xE3069283u,
              "the CRC-32C check value");
static_assert(crc32c(span_of(FOX)) == 0x22620404u, "CRC-32C of the pangram");

static_assert(crc32(span_of(DIGITS)) != crc32c(span_of(DIGITS)),
              "the two polynomials are different functions");

// ---------------------------------------------------------------------------
// The run-time half: a buffer assembled at run time is hashed identically.
// ---------------------------------------------------------------------------

TEST_CASE("a run-time buffer hashes to the pinned vectors")
{
    char const* const text{"0123456789abcdefghijklmnopqrstuvwxyzABCD"};
    Array<u8, 40> buffer{};
    for (usize index{0}; index < 40; ++index)
    {
        buffer[index] = static_cast<u8>(text[index]);
    }
    Span<u8 const> const view{buffer.data(), 40};

    CHECK(fnv1a_32(view) == 0xE7CE0421u);
    CHECK(fnv1a_64(view) == 0x03B00B9209069CA1ull);
    CHECK(xxh64(view) == 0x1B3CE041C106B50Bull);
    CHECK(xxh64(view, 1u) == 0xDE3B635904A663E2ull);
    CHECK(crc32(view) == 0x76061C51u);
    CHECK(crc32c(view) == 0x96EEC87Au);
}

TEST_CASE("an empty span is hashable without a null dereference")
{
    Span<u8 const> const empty{};

    CHECK(fnv1a_32(empty) == 0x811C9DC5u);
    CHECK(fnv1a_64(empty) == 0xCBF29CE484222325ull);
    CHECK(xxh64(empty) == 0xEF46DB3751D8E999ull);
    CHECK(crc32(empty) == 0u);
    CHECK(crc32c(empty) == 0u);
}
