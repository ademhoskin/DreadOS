#pragma once

/// @file hash.hpp
/// @brief Byte hashes and CRC checksums over a `Span`, with compile-time tables.
///
/// FNV-1a (32 and 64 bit), XXH64, CRC-32 and CRC-32C. Each takes a view of bytes and returns one
/// word; nothing here streams, owns memory or allocates.
///
/// **Determinism is part of the contract.** Both CRC tables are built by a `constexpr` function at
/// translation time and stored as `constexpr` objects, so there is no initializer to run and no
/// byte order to depend on. The hash functions read their input byte by byte and assemble words
/// little-endian by hand, so the result is the same on either architecture the library targets.
///
/// **These are not cryptographic.** FNV-1a and XXH64 are fast distribution and fingerprint
/// functions; CRC-32 and CRC-32C detect accidental corruption, not a deliberate one.
///
/// @unc A hash that collides, and an input that is not the
/// one the sender meant: neither is detected, because none of these carries
/// length or provenance and none is a MAC. XXH64 is XXH64 with the standard
/// parameters only -- seed 0 by default, little-endian input assumed -- and the
/// CRC functions implement the reflected polynomials used by zlib (CRC-32) and
/// iSCSI/ext4 (CRC-32C), initial value and final XOR fixed; a protocol with
/// different parameters needs its own wrapper.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
namespace detail
{
/// The 32-bit FNV-1a offset basis.
inline constexpr u32 FNV1A_32_OFFSET_BASIS = 0x811C9DC5u;

/// The 32-bit FNV-1a prime.
inline constexpr u32 FNV1A_32_PRIME = 0x01000193u;

/// The 64-bit FNV-1a offset basis.
inline constexpr u64 FNV1A_64_OFFSET_BASIS = 0xCBF29CE484222325ull;

/// The 64-bit FNV-1a prime.
inline constexpr u64 FNV1A_64_PRIME = 0x100000001B3ull;

/// The CRC-32 reflected polynomial (zlib, PNG, Ethernet).
inline constexpr u32 CRC32_POLYNOMIAL = 0xEDB88320u;

/// The CRC-32C reflected polynomial (iSCSI, ext4, SSE4.2).
inline constexpr u32 CRC32C_POLYNOMIAL = 0x82F63B78u;

/// Builds a 256-entry reflected CRC table.
///
/// @param polynomial the reflected polynomial
/// @return the table, byte-indexed
/// @note `constexpr`, so the table is data in the object file rather than work
/// done before `main`; the library's no-global-ctor rule depends on that.
/// @note One table per polynomial has to be built per translation unit that
/// includes this header -- 2048 shift steps, at compile time, and `constexpr`
/// arrays are deduplicated by the linker only for the `inline` variable below.
[[nodiscard]] constexpr auto make_crc_table(u32 polynomial) noexcept -> Array<u32, 256>
{
    Array<u32, 256> table{};
    for (u32 index = 0; index < 256u; ++index)
    {
        u32 crc = index;
        for (u32 bit = 0; bit < 8u; ++bit)
        {
            if ((crc & 1u) != 0u)
            {
                crc = static_cast<u32>(crc >> 1u) ^ polynomial;
            }
            else
            {
                crc = static_cast<u32>(crc >> 1u);
            }
        }
        table[index] = crc;
    }
    return table;
}

/// The CRC-32 table, generated at compile time.
inline constexpr Array<u32, 256> CRC32_TABLE = make_crc_table(CRC32_POLYNOMIAL);

/// The CRC-32C table, generated at compile time.
inline constexpr Array<u32, 256> CRC32C_TABLE = make_crc_table(CRC32C_POLYNOMIAL);

/// @param value the word to rotate
/// @param count the rotate distance, in `1..63`
/// @return `value` rotated left
[[nodiscard]] constexpr auto rotl64(u64 value, u32 count) noexcept -> u64
{
    return static_cast<u64>(value << count) | (value >> (64u - count));
}

/// @param bytes the buffer
/// @param offset the first of the four bytes
/// @return the little-endian word those bytes encode
[[nodiscard]] constexpr auto read_u32_le(Span<u8 const> bytes, usize offset) noexcept -> u32
{
    return static_cast<u32>(bytes[offset]) |
           (static_cast<u32>(bytes[offset + 1]) << 8u) |
           (static_cast<u32>(bytes[offset + 2]) << 16u) |
           (static_cast<u32>(bytes[offset + 3]) << 24u);
}

/// @param bytes the buffer
/// @param offset the first of the eight bytes
/// @return the little-endian word those bytes encode
[[nodiscard]] constexpr auto read_u64_le(Span<u8 const> bytes, usize offset) noexcept -> u64
{
    return static_cast<u64>(read_u32_le(bytes, offset)) |
           (static_cast<u64>(read_u32_le(bytes, offset + 4)) << 32u);
}

/// The XXH64 stripe round.
///
/// @param accumulator the running state
/// @param input the 64-bit stripe
/// @return the updated state
[[nodiscard]] constexpr auto xxh64_round(u64 accumulator, u64 input) noexcept -> u64
{
    constexpr u64 PRIME_1  = 0x9E3779B185EBCA87ull;
    constexpr u64 PRIME_2  = 0xC2B2AE3D27D4EB4Full;
    accumulator           += input * PRIME_2;
    accumulator            = rotl64(accumulator, 31u);
    accumulator           *= PRIME_1;
    return accumulator;
}

/// Folds one stripe accumulator into the running hash.
///
/// @param hash the running hash
/// @param accumulator the stripe accumulator
/// @return the updated hash
[[nodiscard]] constexpr auto xxh64_merge_round(u64 hash, u64 accumulator) noexcept -> u64
{
    constexpr u64 PRIME_1  = 0x9E3779B185EBCA87ull;
    constexpr u64 PRIME_4  = 0x85EBCA77C2B2AE63ull;
    hash                  ^= xxh64_round(0u, accumulator);
    hash                   = hash * PRIME_1 + PRIME_4;
    return hash;
}

/// The XXH64 final avalanche.
///
/// @param hash the pre-avalanche hash
/// @return the mixed hash
[[nodiscard]] constexpr auto xxh64_avalanche(u64 hash) noexcept -> u64
{
    constexpr u64 PRIME_2  = 0xC2B2AE3D27D4EB4Full;
    constexpr u64 PRIME_3  = 0x165667B19E3779F9ull;
    hash                  ^= hash >> 33u;
    hash                  *= PRIME_2;
    hash                  ^= hash >> 29u;
    hash                  *= PRIME_3;
    hash                  ^= hash >> 32u;
    return hash;
}
}  // namespace detail

/// The 32-bit FNV-1a hash of `data`.
///
/// @param data the bytes to hash
/// @return the FNV-1a hash, with the standard offset basis and prime
[[nodiscard]] constexpr auto fnv1a_32(Span<u8 const> data) noexcept -> u32
{
    u32 hash = detail::FNV1A_32_OFFSET_BASIS;
    for (u8 const byte : data)
    {
        hash ^= static_cast<u32>(byte);
        hash *= detail::FNV1A_32_PRIME;
    }
    return hash;
}

/// The 64-bit FNV-1a hash of `data`.
///
/// @param data the bytes to hash
/// @return the FNV-1a hash, with the standard offset basis and prime
[[nodiscard]] constexpr auto fnv1a_64(Span<u8 const> data) noexcept -> u64
{
    u64 hash = detail::FNV1A_64_OFFSET_BASIS;
    for (u8 const byte : data)
    {
        hash ^= static_cast<u64>(byte);
        hash *= detail::FNV1A_64_PRIME;
    }
    return hash;
}

/// The XXH64 hash of `data`.
///
/// @param data the bytes to hash
/// @param seed the starting value; zero is the conventional default
/// @return the 64-bit hash
/// @note Byte-for-byte the reference algorithm, so an `xxhsum -H1` run over the
/// same bytes gives the same number.
[[nodiscard]] constexpr auto xxh64(Span<u8 const> data, u64 seed = 0u) noexcept -> u64
{
    constexpr u64 PRIME_1 = 0x9E3779B185EBCA87ull;
    constexpr u64 PRIME_2 = 0xC2B2AE3D27D4EB4Full;
    constexpr u64 PRIME_3 = 0x165667B19E3779F9ull;
    constexpr u64 PRIME_4 = 0x85EBCA77C2B2AE63ull;
    constexpr u64 PRIME_5 = 0x27D4EB2F165667C5ull;

    usize const length = data.size();
    usize offset       = 0;
    u64 hash           = 0;

    if (length >= 32u)
    {
        u64 accumulator_1 = seed + PRIME_1 + PRIME_2;
        u64 accumulator_2 = seed + PRIME_2;
        u64 accumulator_3 = seed;
        u64 accumulator_4 = seed - PRIME_1;
        while (offset + 32u <= length)
        {
            accumulator_1 = detail::xxh64_round(accumulator_1, detail::read_u64_le(data, offset));
            accumulator_2 =
                detail::xxh64_round(accumulator_2, detail::read_u64_le(data, offset + 8u));
            accumulator_3 =
                detail::xxh64_round(accumulator_3, detail::read_u64_le(data, offset + 16u));
            accumulator_4 =
                detail::xxh64_round(accumulator_4, detail::read_u64_le(data, offset + 24u));
            offset += 32u;
        }
        hash = detail::rotl64(accumulator_1, 1u) +
               detail::rotl64(accumulator_2, 7u) +
               detail::rotl64(accumulator_3, 12u) +
               detail::rotl64(accumulator_4, 18u);
        hash = detail::xxh64_merge_round(hash, accumulator_1);
        hash = detail::xxh64_merge_round(hash, accumulator_2);
        hash = detail::xxh64_merge_round(hash, accumulator_3);
        hash = detail::xxh64_merge_round(hash, accumulator_4);
    }
    else
    {
        hash = seed + PRIME_5;
    }

    hash += static_cast<u64>(length);
    while (offset + 8u <= length)
    {
        u64 const stripe  = detail::xxh64_round(0u, detail::read_u64_le(data, offset));
        hash             ^= stripe;
        hash              = detail::rotl64(hash, 27u) * PRIME_1 + PRIME_4;
        offset           += 8u;
    }
    if (offset + 4u <= length)
    {
        hash   ^= static_cast<u64>(detail::read_u32_le(data, offset)) * PRIME_1;
        hash    = detail::rotl64(hash, 23u) * PRIME_2 + PRIME_3;
        offset += 4u;
    }
    while (offset < length)
    {
        hash ^= static_cast<u64>(data[offset]) * PRIME_5;
        hash  = detail::rotl64(hash, 11u) * PRIME_1;
        ++offset;
    }
    return detail::xxh64_avalanche(hash);
}

/// The CRC-32 checksum of `data` (zlib parameters).
///
/// @param data the bytes to check
/// @return the CRC, with the standard initial value and final XOR applied
[[nodiscard]] constexpr auto crc32(Span<u8 const> data) noexcept -> u32
{
    u32 crc = 0xFFFFFFFFu;
    for (u8 const byte : data)
    {
        crc = detail::CRC32_TABLE[(crc ^ static_cast<u32>(byte)) & 0xFFu] ^ (crc >> 8u);
    }
    return crc ^ 0xFFFFFFFFu;
}

/// The CRC-32C checksum of `data` (iSCSI parameters).
///
/// @param data the bytes to check
/// @return the CRC, with the standard initial value and final XOR applied
[[nodiscard]] constexpr auto crc32c(Span<u8 const> data) noexcept -> u32
{
    u32 crc = 0xFFFFFFFFu;
    for (u8 const byte : data)
    {
        crc = detail::CRC32C_TABLE[(crc ^ static_cast<u32>(byte)) & 0xFFu] ^ (crc >> 8u);
    }
    return crc ^ 0xFFFFFFFFu;
}
}  // namespace dreadstd::core
