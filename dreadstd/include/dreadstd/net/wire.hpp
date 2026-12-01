#pragma once

/// @file wire.hpp
/// @brief Little-endian, versioned encoding for the remote regime.
///
/// `wire` is the codec for messages that leave the machine: `WireWriter`
/// appends fixed-width integers and strings to a caller's buffer, `WireReader`
/// reads them back, and every value is written least-significant byte first so
/// the bytes mean the same thing on either end.
///
/// **A separate module, used only when the peer is another machine.** Two
/// endpoints on one host share a layout, so they copy message bytes straight
/// through a `RingBuffer` and pay nothing for this header; there is no
/// serialisation on the local path, and `endpoint.hpp` includes nothing from
/// here. What `wire` buys is a byte order and a length-encoded string, which is
/// only worth a per-byte loop when the receiver's layout cannot be assumed.
///
/// **Versioned at the frame, not the value.** A frame starts with `WIRE_MAGIC`
/// and one version byte; `write_header` emits both and `read_header` checks
/// both, so a peer of a different build fails once, at the frame boundary,
/// instead of decoding garbage field by field. There is no negotiation and no
/// back-compatible decoding of an older version: bumping `WIRE_VERSION` makes
/// every older frame `BadVersion`, which is a configuration error the caller
/// can see.
///
/// **Integers.** 1, 2, 4 or 8 bytes, signed or unsigned; a signed value is its
/// two's complement bit pattern, which C++20 and later mandate, so the same
/// code writes and reads both. A width the header does not name, such as a
/// 3-byte or a 16-byte field, is refused by `WireInteger` rather than silently
/// truncated.
///
/// **Every decode is bounded.** A read past the end of the buffer returns
/// `Truncated` and consumes nothing, so a short frame from a hostile or
/// half-written peer cannot read past its end; a write that does not fit
/// returns `TooLong` and leaves the buffer untouched.
///
/// @unc Round-tripping proves the encoding agrees with itself, not with a
/// peer: nothing here compares against an external format definition, so two
/// builds that change a field's width or order agree with themselves and not
/// with each other, and `WIRE_VERSION` is only as good as the discipline of
/// bumping it. Padding inside a message struct is not encoded, because the API
/// encodes scalars and strings, not structs: a caller who casts a struct to
/// bytes and hands it over skips every check this header makes.
/// `put_string`/`get_string` copy character by character and check the length,
/// but nothing validates the bytes as text, and nothing checks that a length
/// prefix was not tampered with beyond the buffer's own end. Encoding is not
/// authenticated: a frame that passes `read_header` may still be forged or
/// corrupted, and no checksum is written.

#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::net
{
using dreadstd::core::Integer;
using dreadstd::core::Result;
using dreadstd::core::Span;
using dreadstd::core::Unit;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreadstd::core::usize;
/// The four bytes every frame starts with, little-endian: `56 53 44 54`, or
/// "VSDT".
inline constexpr u32 WIRE_MAGIC{0x54445356u};

/// The bytes a frame header occupies: the magic and the version byte.
///
/// `write_header` emits exactly this many bytes, and `read_header` consumes
/// exactly this many on success.
inline constexpr usize WIRE_HEADER_SIZE{sizeof(u32) + sizeof(u8)};

/// The frame format this header writes and accepts.
///
/// Bumped when an encoding changes in a way an older reader would misread. A
/// frame carrying any other value is `WireError::BadVersion`.
inline constexpr u8 WIRE_VERSION{1};

/// Why an encode or decode moved nothing.
enum class WireError : u8
{
    Truncated,   ///< decode: the buffer ended before the field did; nothing was
                 ///< consumed
    BadMagic,    ///< decode: the frame does not start with `WIRE_MAGIC`
    BadVersion,  ///< decode: the frame's version byte is not `WIRE_VERSION`
    TooLong,     ///< encode: the value does not fit the writer's buffer, or the
                 ///< destination is short
};

/// An integer `wire` encodes: a fixed width of 1, 2, 4 or 8 bytes.
///
/// Signed and unsigned both qualify; the signed form is encoded as its two's
/// complement pattern, which is well defined since C++20.
///
/// @tparam T the candidate type
template<typename T>
concept WireInteger =
    Integer<T> &&
    (sizeof(T) == 1 || sizeof(T) == 2 || sizeof(T) == 4 || sizeof(T) == 8);

/// Appends little-endian values to a caller's buffer.
///
/// The writer holds no storage: it tracks how much of the buffer is used, and
/// each `put` either appends the whole value or leaves the buffer untouched.
/// `written` is the prefix to hand to the transport.
///
/// @note Not a stream: there is no buffering, no flushing and no state a copy
/// would have to reason about, so copying a writer copies its position.
class WireWriter
{
public:
    /// @param buffer the storage to write into
    explicit constexpr WireWriter(Span<u8> buffer) noexcept : m_buffer{buffer}
    {
    }

    /// Appends `value` low-order byte first.
    ///
    /// @tparam T the integer type; see `WireInteger`
    /// @param value the value to encode
    /// @return success, or `WireError::TooLong` with nothing written
    template<WireInteger T>
    [[nodiscard]] constexpr auto put(T value) noexcept
        -> Result<Unit, WireError>
    {
        if (remaining() < sizeof(T))
        {
            return Result<Unit, WireError>::err(WireError::TooLong);
        }

        // The low `sizeof(T)` bytes of the widened value. Sign extension makes
        // the low bytes the two's complement pattern for a signed value too,
        // which is what the decoder reconstructs.
        u64 const bits{static_cast<u64>(value)};
        usize const start{m_used};
        for (usize index{0}; index < sizeof(T); ++index)
        {
            m_buffer[start + index] = static_cast<u8>(bits >> (index * 8));
        }
        m_used = start + sizeof(T);
        return Unit{};
    }

    /// Appends a `u32` length prefix and then the bytes of `text`.
    ///
    /// @param text the characters to encode; each character is one byte
    /// @return success, or `WireError::TooLong` with nothing written
    /// @note The length is a count of bytes, not of characters in any encoding:
    /// this is a byte string with a bound, and a caller with a wider encoding
    /// converts first.
    [[nodiscard]] constexpr auto put_string(Span<char const> text) noexcept
        -> Result<Unit, WireError>
    {
        if (text.size() > usize{0xFFFF'FFFFu} ||
            remaining() < sizeof(u32) + text.size())
        {
            return Result<Unit, WireError>::err(WireError::TooLong);
        }

        auto const prefix{put(static_cast<u32>(text.size()))};
        if (!prefix.has_value())
        {
            return prefix;
        }

        usize const start{m_used};
        for (usize index{0}; index < text.size(); ++index)
        {
            m_buffer[start + index] = static_cast<u8>(text[index]);
        }
        m_used = start + text.size();
        return Unit{};
    }

    /// @return the bytes written so far, the prefix of the buffer to transmit
    [[nodiscard]] constexpr auto written() const noexcept -> Span<u8 const>
    {
        return {m_buffer.data(), m_used};
    }

    /// @return the number of bytes still unused
    [[nodiscard]] constexpr auto remaining() const noexcept -> usize
    {
        return m_buffer.size() - m_used;
    }

private:
    Span<u8> m_buffer;  ///< the caller's storage; not owned
    usize m_used{};     ///< bytes written so far
};

/// Reads little-endian values out of a caller's buffer.
///
/// Every read is bounded by the buffer: a field that does not fit is
/// `Truncated` and consumes nothing, so a truncated frame is rejected rather
/// than read past its end. `consumed` and `remaining` are how a caller checks
/// the frame had no trailing bytes.
class WireReader
{
public:
    /// @param buffer the encoded bytes
    explicit constexpr WireReader(Span<u8 const> buffer) noexcept
        : m_buffer{buffer}
    {
    }

    /// Reads one little-endian integer.
    ///
    /// @tparam T the integer type; see `WireInteger`
    /// @return the value, or `WireError::Truncated` with nothing consumed
    template<WireInteger T>
    [[nodiscard]] constexpr auto get() noexcept -> Result<T, WireError>
    {
        if (remaining() < sizeof(T))
        {
            return Result<T, WireError>::err(WireError::Truncated);
        }

        u64 bits{0};
        usize const start{m_used};
        for (usize index{0}; index < sizeof(T); ++index)
        {
            bits |= static_cast<u64>(m_buffer[start + index]) << (index * 8);
        }
        m_used = start + sizeof(T);
        // Explicit and defined: C++20 mandates two's complement, so a pattern
        // above the signed range is the congruent negative value.
        return static_cast<T>(bits);
    }

    /// Reads a length-prefixed string into `destination`.
    ///
    /// @param destination where the bytes are copied
    /// @return the number of bytes decoded, or `WireError::Truncated` when the
    /// frame ends early, or `WireError::TooLong` when `destination` is shorter
    /// than the encoded string
    /// @note A copy, not a view: the decoder cannot hand back a `char` view of
    /// a `u8` buffer without reinterpreting it, and this library keeps that
    /// cast in `byte_cast.hpp`. On failure the length prefix has been consumed
    /// and the frame is abandoned; nothing here can resume a partial decode.
    [[nodiscard]] constexpr auto get_string(Span<char> destination) noexcept
        -> Result<usize, WireError>
    {
        auto const length{get<u32>()};
        if (!length.has_value())
        {
            return Result<usize, WireError>::err(length.error());
        }

        usize const count{static_cast<usize>(*length)};
        if (remaining() < count)
        {
            return Result<usize, WireError>::err(WireError::Truncated);
        }
        if (destination.size() < count)
        {
            return Result<usize, WireError>::err(WireError::TooLong);
        }

        usize const start{m_used};
        for (usize index{0}; index < count; ++index)
        {
            destination[index] = static_cast<char>(m_buffer[start + index]);
        }
        m_used = start + count;
        return count;
    }

    /// @return the number of bytes consumed so far
    [[nodiscard]] constexpr auto consumed() const noexcept -> usize
    {
        return m_used;
    }

    /// @return the number of bytes not yet consumed
    [[nodiscard]] constexpr auto remaining() const noexcept -> usize
    {
        return m_buffer.size() - m_used;
    }

private:
    Span<u8 const> m_buffer;  ///< the caller's bytes; not owned
    usize m_used{};           ///< bytes consumed so far
};

/// Prepends the frame header: `WIRE_MAGIC`, then `WIRE_VERSION`.
///
/// @param writer the writer positioned at the frame's first byte
/// @return success, or `WireError::TooLong` when fewer than five bytes remain
/// @note Call it first: the header is the framing, not a field, so a reader
/// that does not start here is reading something that is not a frame.
[[nodiscard]] constexpr auto write_header(WireWriter& writer) noexcept
    -> Result<Unit, WireError>
{
    auto const magic{writer.put<u32>(WIRE_MAGIC)};
    if (!magic.has_value())
    {
        return magic;
    }

    auto const version{writer.put<u8>(WIRE_VERSION)};
    if (!version.has_value())
    {
        return version;
    }
    return Unit{};
}

/// Reads the frame header and checks the magic and the version.
///
/// @param reader the reader positioned at the frame's first byte
/// @return success, `WireError::Truncated`, `WireError::BadMagic`, or
/// `WireError::BadVersion`
/// @note The magic is checked before the version: a frame of another format is
/// `BadMagic` whatever its fifth byte says, so a peer speaking a different
/// protocol is distinguishable from a peer of another version.
[[nodiscard]] constexpr auto read_header(WireReader& reader) noexcept
    -> Result<Unit, WireError>
{
    auto const magic{reader.get<u32>()};
    if (!magic.has_value())
    {
        return Result<Unit, WireError>::err(magic.error());
    }
    if (*magic != WIRE_MAGIC)
    {
        return Result<Unit, WireError>::err(WireError::BadMagic);
    }

    auto const version{reader.get<u8>()};
    if (!version.has_value())
    {
        return Result<Unit, WireError>::err(version.error());
    }
    if (*version != WIRE_VERSION)
    {
        return Result<Unit, WireError>::err(WireError::BadVersion);
    }
    return Unit{};
}
}  // namespace dreadstd::net
