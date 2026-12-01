// Tests for dreadstd::net::wire -- the little-endian, versioned remote-regime
// codec.
//
// The round trips are `constexpr`, so the encoder and the decoder agreeing is a
// compile-time fact for every width and both signednesses, and the boundary
// values are `static_assert`s rather than checks a build could skip. The
// runtime tests cover what a constant expression cannot: the byte order on the
// wire, a truncated read at the end of an unmapped page, a version mismatch,
// and the length-prefixed string.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/net/wire.hpp>

#include <doctest/doctest.h>
#include <sys/mman.h>
#include <unistd.h>

using dreadstd::core::Array;
using dreadstd::core::i16;
using dreadstd::core::i32;
using dreadstd::core::i64;
using dreadstd::core::i8;
using dreadstd::net::read_header;
using dreadstd::core::Span;
using dreadstd::core::u16;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreadstd::core::usize;
using dreadstd::net::WIRE_HEADER_SIZE;
using dreadstd::net::WIRE_VERSION;
using dreadstd::net::WireError;
using dreadstd::net::WireReader;
using dreadstd::net::WireWriter;
using dreadstd::net::write_header;

namespace
{
using dreadstd::net::WireInteger;

/// Encodes `value` and decodes it again, in a buffer of its own.
///
/// @param value the value to round-trip
/// @return whether the decode returned exactly `value` and consumed the buffer
template<WireInteger T>
[[nodiscard]] constexpr auto round_trip(T value) noexcept -> bool
{
    Array<u8, 16> buffer{};
    WireWriter writer{Span<u8>(buffer.data(), sizeof(buffer))};
    if (!writer.put(value).has_value())
    {
        return false;
    }
    if (writer.written().size() != sizeof(T))
    {
        return false;
    }

    WireReader reader{writer.written()};
    auto const got{reader.get<T>()};
    if (!got.has_value())
    {
        return false;
    }
    return *got == value &&
           reader.consumed() == sizeof(T) &&
           reader.remaining() == 0;
}

/// @return whether a `u32` is written least-significant byte first
[[nodiscard]] constexpr auto encodes_little_endian() noexcept -> bool
{
    Array<u8, 4> buffer{};
    WireWriter writer{Span<u8>(buffer.data(), sizeof(buffer))};
    if (!writer.put<u32>(0x1122'3344u).has_value())
    {
        return false;
    }
    return buffer[0] == 0x44 &&
           buffer[1] == 0x33 &&
           buffer[2] == 0x22 &&
           buffer[3] == 0x11;
}

/// Reads a type from a buffer shorter than it and expects `Truncated`.
///
/// @tparam T the field type to attempt
/// @param available how many bytes the buffer holds
template<WireInteger T> auto expect_truncated(usize available) -> void
{
    Array<u8, 8> buffer{};
    WireReader reader{Span<u8 const>(buffer.data(), available)};
    auto const got{reader.get<T>()};
    REQUIRE_FALSE(got.has_value());
    CHECK(got.error() == WireError::Truncated);
    CHECK(reader.consumed() == 0);
    CHECK(reader.remaining() == available);
}
}  // namespace

// ---------------------------------------------------------------------------
// Compile-time: every width, both signednesses, at its boundaries
// ---------------------------------------------------------------------------

static_assert(round_trip<u8>(0));
static_assert(round_trip<u8>(0xFF));
static_assert(round_trip<i8>(0));
static_assert(round_trip<i8>(-128));
static_assert(round_trip<i8>(127));

static_assert(round_trip<u16>(0));
static_assert(round_trip<u16>(0xFFFF));
static_assert(round_trip<i16>(-32'768));
static_assert(round_trip<i16>(32'767));

static_assert(round_trip<u32>(0));
static_assert(round_trip<u32>(0xFFFF'FFFFu));
static_assert(round_trip<i32>(-2'147'483'647 - 1));
static_assert(round_trip<i32>(2'147'483'647));

static_assert(round_trip<u64>(0));
static_assert(round_trip<u64>(0xFFFF'FFFF'FFFF'FFFFull));
static_assert(round_trip<i64>(-9'223'372'036'854'775'807ll - 1));
static_assert(round_trip<i64>(9'223'372'036'854'775'807ll));

static_assert(round_trip<usize>(0));
static_assert(round_trip<usize>(usize{0xFFFF'FFFF'FFFF'FFFFull}));

// The wire order is little-endian: the least-significant byte goes first.
static_assert(encodes_little_endian());

// ---------------------------------------------------------------------------
// Byte order and bookkeeping
// ---------------------------------------------------------------------------

TEST_CASE("a field is written least-significant byte first")
{
    Array<u8, 8> buffer{};
    WireWriter writer{Span<u8>(buffer.data(), sizeof(buffer))};

    REQUIRE(writer.put<u16>(0x1234).has_value());
    CHECK(buffer[0] == 0x34);
    CHECK(buffer[1] == 0x12);
    CHECK(writer.written().size() == 2);
    CHECK(writer.remaining() == 6);

    REQUIRE(writer.put<i16>(-2).has_value());
    CHECK(buffer[2] == 0xFE);
    CHECK(buffer[3] == 0xFF);
    CHECK(writer.written().size() == 4);

    WireReader reader{writer.written()};
    auto const first{reader.get<u16>()};
    REQUIRE(first.has_value());
    CHECK(*first == 0x1234);
    auto const second{reader.get<i16>()};
    REQUIRE(second.has_value());
    CHECK(*second == -2);
    CHECK(reader.consumed() == 4);
    CHECK(reader.remaining() == 0);
}

// ---------------------------------------------------------------------------
// A write that does not fit writes nothing
// ---------------------------------------------------------------------------

TEST_CASE("a field with no room is rejected and writes nothing")
{
    Array<u8, 3> buffer{};
    WireWriter writer{Span<u8>(buffer.data(), sizeof(buffer))};

    auto const got{writer.put<u32>(0x1234'5678u)};
    REQUIRE_FALSE(got.has_value());
    CHECK(got.error() == WireError::TooLong);
    CHECK(writer.written().size() == 0);
    CHECK(writer.remaining() == 3);
    CHECK(buffer[0] == 0);
}

// ---------------------------------------------------------------------------
// A short read is rejected, and never past the end of the buffer
// ---------------------------------------------------------------------------

TEST_CASE("a field one byte short is truncated and consumes nothing")
{
    expect_truncated<u8>(0);
    expect_truncated<u16>(1);
    expect_truncated<i16>(1);
    expect_truncated<u32>(3);
    expect_truncated<i32>(3);
    expect_truncated<u64>(7);
    expect_truncated<i64>(7);
}

TEST_CASE("a truncated field at the end of a page does not read the next one")
{
    long const raw_page{sysconf(_SC_PAGESIZE)};
    REQUIRE(raw_page > 0);
    usize const page{static_cast<usize>(raw_page)};

    // Two pages, the second unmapped: a four-byte read that started three bytes
    // before the boundary would fault instead of returning a value.
    auto* const base{
        static_cast<u8*>(mmap(nullptr, page * 2, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE | MAP_ANONYMOUS, -1, 0))};
    REQUIRE(base != MAP_FAILED);
    REQUIRE(mprotect(base + page, page, PROT_NONE) == 0);

    u8* const tail{base + page - 3};
    tail[-1] = 0xAA;
    for (usize index{0}; index < 3; ++index)
    {
        tail[index] = 0xFF;
    }

    WireReader short_reader{Span<u8 const>(tail, 3)};
    auto const rejected{short_reader.get<u32>()};
    CHECK_FALSE(rejected.has_value());
    CHECK(rejected.error() == WireError::Truncated);
    CHECK(short_reader.consumed() == 0);

    // One byte earlier, the same value fits and the guard page is never
    // touched.
    WireReader fitting{Span<u8 const>(tail - 1, 4)};
    auto const read{fitting.get<u32>()};
    REQUIRE(read.has_value());
    CHECK(*read == 0xFFFF'FFAAu);

    CHECK(munmap(base, page * 2) == 0);
}

// ---------------------------------------------------------------------------
// The frame header: magic plus version
// ---------------------------------------------------------------------------

TEST_CASE("a header round-trips through the decoder")
{
    Array<u8, WIRE_HEADER_SIZE> frame{};
    WireWriter writer{Span<u8>(frame.data(), sizeof(frame))};
    REQUIRE(write_header(writer).has_value());
    CHECK(writer.written().size() == WIRE_HEADER_SIZE);
    CHECK(frame[0] == 0x56);
    CHECK(frame[1] == 0x53);
    CHECK(frame[2] == 0x44);
    CHECK(frame[3] == 0x54);
    CHECK(frame[4] == WIRE_VERSION);

    WireReader reader{writer.written()};
    CHECK(read_header(reader).has_value());
    CHECK(reader.remaining() == 0);
}

TEST_CASE("another format is BadMagic")
{
    Array<u8, WIRE_HEADER_SIZE> frame{};
    WireWriter writer{Span<u8>(frame.data(), sizeof(frame))};
    REQUIRE(writer.put<u32>(0x1234'5678u).has_value());
    REQUIRE(writer.put<u8>(WIRE_VERSION).has_value());

    WireReader reader{writer.written()};
    auto const got{read_header(reader)};
    REQUIRE_FALSE(got.has_value());
    CHECK(got.error() == WireError::BadMagic);
}

TEST_CASE("a version mismatch is BadVersion")
{
    Array<u8, WIRE_HEADER_SIZE> frame{};
    WireWriter writer{Span<u8>(frame.data(), sizeof(frame))};
    REQUIRE(write_header(writer).has_value());
    frame[4] = static_cast<u8>(WIRE_VERSION + 1);

    WireReader reader{writer.written()};
    auto const got{read_header(reader)};
    REQUIRE_FALSE(got.has_value());
    CHECK(got.error() == WireError::BadVersion);
}

TEST_CASE("a header that stops early is Truncated")
{
    using dreadstd::net::WIRE_MAGIC;

    SUBCASE("no bytes at all")
    {
        WireReader reader{Span<u8 const>()};
        auto const got{read_header(reader)};
        REQUIRE_FALSE(got.has_value());
        CHECK(got.error() == WireError::Truncated);
        CHECK(reader.consumed() == 0);
    }

    SUBCASE("the magic only")
    {
        Array<u8, 4> frame{};
        WireWriter writer{Span<u8>(frame.data(), sizeof(frame))};
        REQUIRE(writer.put<u32>(WIRE_MAGIC).has_value());

        WireReader reader{writer.written()};
        auto const got{read_header(reader)};
        REQUIRE_FALSE(got.has_value());
        CHECK(got.error() == WireError::Truncated);
        CHECK(reader.consumed() == 4);
    }

    SUBCASE("a header writer with a small buffer")
    {
        Array<u8, 4> frame{};
        WireWriter writer{Span<u8>(frame.data(), sizeof(frame))};
        auto const got{write_header(writer)};
        REQUIRE_FALSE(got.has_value());
        CHECK(got.error() == WireError::TooLong);
    }
}

// ---------------------------------------------------------------------------
// Strings: a u32 length prefix and the bytes
// ---------------------------------------------------------------------------

TEST_CASE("a string round-trips through its length prefix")
{
    Array<u8, 32> frame{};
    WireWriter writer{Span<u8>(frame.data(), sizeof(frame))};

    char const text[]{"dreadstd"};
    REQUIRE(writer.put_string(Span<char const>(text, 4)).has_value());
    CHECK(writer.written().size() == 8);
    CHECK(frame[0] == 4);
    CHECK(frame[1] == 0);
    CHECK(frame[4] == 'd');
    CHECK(frame[7] == 'a');

    WireReader reader{writer.written()};
    Array<char, 8> out{};
    auto const count{reader.get_string(Span<char>(out.data(), sizeof(out)))};
    REQUIRE(count.has_value());
    CHECK(*count == 4);
    CHECK(out[0] == 'd');
    CHECK(out[1] == 'r');
    CHECK(out[2] == 'e');
    CHECK(out[3] == 'a');
    CHECK(out[4] == '\0');
    CHECK(reader.remaining() == 0);
}

TEST_CASE("an empty string is a zero length and no bytes")
{
    Array<u8, 8> frame{};
    WireWriter writer{Span<u8>(frame.data(), sizeof(frame))};
    REQUIRE(writer.put_string(Span<char const>()).has_value());
    CHECK(writer.written().size() == 4);

    WireReader reader{writer.written()};
    Array<char, 4> out{};
    auto const count{reader.get_string(Span<char>(out.data(), sizeof(out)))};
    REQUIRE(count.has_value());
    CHECK(*count == 0);
    CHECK(reader.remaining() == 0);
}

TEST_CASE("a string that does not fit is rejected in both directions")
{
    SUBCASE("the writer's buffer is too small")
    {
        Array<u8, 8> frame{};
        WireWriter writer{Span<u8>(frame.data(), sizeof(frame))};
        char const text[]{"abcdefgh"};
        auto const got{writer.put_string(Span<char const>(text, 5))};
        REQUIRE_FALSE(got.has_value());
        CHECK(got.error() == WireError::TooLong);
        CHECK(writer.written().size() == 0);
    }

    SUBCASE("the length prefix claims more than the frame holds")
    {
        Array<u8, 8> frame{};
        WireWriter writer{Span<u8>(frame.data(), sizeof(frame))};
        char const text[]{"dreadstd"};
        REQUIRE(writer.put_string(Span<char const>(text, 4)).has_value());

        // The frame now stops after two characters of the four it declares.
        WireReader reader{Span<u8 const>(frame.data(), 6)};
        Array<char, 8> out{};
        auto const got{reader.get_string(Span<char>(out.data(), sizeof(out)))};
        REQUIRE_FALSE(got.has_value());
        CHECK(got.error() == WireError::Truncated);
    }

    SUBCASE("the destination is shorter than the string")
    {
        Array<u8, 8> frame{};
        WireWriter writer{Span<u8>(frame.data(), sizeof(frame))};
        char const text[]{"dreadstd"};
        REQUIRE(writer.put_string(Span<char const>(text, 4)).has_value());

        WireReader reader{writer.written()};
        Array<char, 3> out{};
        auto const got{reader.get_string(Span<char>(out.data(), sizeof(out)))};
        REQUIRE_FALSE(got.has_value());
        CHECK(got.error() == WireError::TooLong);
        CHECK(reader.consumed() == 4);
    }

    SUBCASE("a length beyond the u32 prefix is refused")
    {
        // The span is never dereferenced: the length guard rejects it first,
        // which is the property under test.
        char const text[]{"dreadstd"};
        usize const beyond_prefix{usize{0x1'0000'0000ull}};
        Array<u8, 16> frame{};
        WireWriter writer{Span<u8>(frame.data(), sizeof(frame))};
        auto const got{
            writer.put_string(Span<char const>(text, beyond_prefix))};
        REQUIRE_FALSE(got.has_value());
        CHECK(got.error() == WireError::TooLong);
    }
}

// ---------------------------------------------------------------------------
// A whole frame: header, scalars, then a string
// ---------------------------------------------------------------------------

TEST_CASE("a frame round-trips field by field")
{
    Array<u8, 64> frame{};
    WireWriter writer{Span<u8>(frame.data(), sizeof(frame))};

    REQUIRE(write_header(writer).has_value());
    REQUIRE(writer.put<u8>(0x7F).has_value());
    REQUIRE(writer.put<i32>(-2).has_value());
    REQUIRE(writer.put<u64>(0x0102'0304'0506'0708ull).has_value());

    char const text[]{"dreadstd"};
    REQUIRE(writer.put_string(Span<char const>(text, 4)).has_value());

    WireReader reader{writer.written()};
    REQUIRE(read_header(reader).has_value());

    auto const tag{reader.get<u8>()};
    REQUIRE(tag.has_value());
    CHECK(*tag == 0x7F);

    auto const offset{reader.get<i32>()};
    REQUIRE(offset.has_value());
    CHECK(*offset == -2);

    auto const address{reader.get<u64>()};
    REQUIRE(address.has_value());
    CHECK(*address == 0x0102'0304'0506'0708ull);

    Array<char, 8> out{};
    auto const count{reader.get_string(Span<char>(out.data(), sizeof(out)))};
    REQUIRE(count.has_value());
    CHECK(*count == 4);
    CHECK(out[0] == 'd');
    CHECK(out[3] == 'a');

    CHECK(reader.remaining() == 0);
    CHECK(reader.consumed() == writer.written().size());
}
