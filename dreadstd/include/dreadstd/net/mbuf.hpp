#pragma once

/// @file mbuf.hpp
/// @brief A single-owner packet header over caller-provided bytes.
///
/// An `Mbuf` is the header a packet queue moves around: a pointer into the
/// storage, the packet length, the storage capacity, the headroom in front of
/// the data, an offload flag word, and the next header in a jumbo chain. The
/// bytes themselves live elsewhere -- a pool frame, a driver's receive buffer
/// -- so the header is small, copyable and allocated by nobody here.
///
/// **Headroom.** `push_front(k)` moves the data pointer back by `k` into the
/// headroom and returns the `k` bytes for the caller to write, which is how a
/// header is prepended without copying the payload. `pop_front(k)` strips `k`
/// bytes off the front: the data pointer moves forward and the headroom grows
/// by the same `k`. Both keep `headroom + length <= capacity`, so the packet
/// never reaches the storage's bounds and the headroom never underflows.
///
/// **Jumbo.** `set_next`/`next` chain headers; a packet too large for one
/// buffer is walked segment by segment. The chain is a plain intrusive list, so
/// walking it is a pointer per segment and nothing allocates.
///
/// **Construction is either checked or a programmer error.**
/// `checked_mbuf(storage, headroom, length)` is the boundary for a length that
/// came from a device or a wire format: it returns the error as a value. The
/// constructor traps instead, because a caller that passes a headroom larger
/// than its own storage has a bug, not an input.
///
/// **Ownership is external.** The header is a value; copying it copies a view
/// of the same bytes. The queue that owns the buffer is what keeps a single
/// owner, a pool is what recycles it, and the datapath rule is hand-off rather
/// than share -- see `@unc` for what that leaves undetected.
///
/// @unc Nothing here detects a double free, nor a
/// second owner: copying the header, handing the same one to two queues, or
/// freeing the buffer while another header still points into it are all
/// undefined behaviour the type does not report. A shared buffer needs an
/// external scheme -- a pool's free list plus a hand-off rule, or a debug
/// quarantine -- because there is no reference count on the fast path. A `next`
/// chain that loops, or that points at a recycled header, is walked until it
/// faults; nothing counts segments or checks that the chain ends. `push_front`
/// does not zero the bytes it hands out, `data()` does not bound a write to
/// `len()`, and `pop_front` past the packet length traps as a programmer error
/// rather than reporting a value.

#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/flags.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::net
{
using dreadstd::core::Flags;
using dreadstd::core::Result;
using dreadstd::core::Span;
using dreadstd::core::Unit;
using dreadstd::core::contract_violation;
using dreadstd::core::u16;
using dreadstd::core::u8;
using dreadstd::core::usize;
/// Why an `Mbuf` operation was refused.
enum class MbufError : u8
{
    NoHeadroom,  ///< `push_front` asked for more bytes than the headroom holds
    NoSpace,     ///< the headroom plus the requested length exceeds the storage
};

/// The offloads a packet may carry.
///
/// A flag word as `Flags<Offload>` rather than four separate booleans: it
/// travels with the packet as one word, and `Flags` refuses an integer operand
/// where an enumerator was meant.
enum class Offload : u16
{
    Checksum = 1u << 0u,  ///< the NIC verified the layer-4 checksum
    Tso      = 1u << 1u,  ///< large-send offload was applied to this segment
    Gro      = 1u << 2u,  ///< receive coalescing joined this segment
    Vlan     = 1u << 3u,  ///< a VLAN tag is present in the frame
};

/// A packet header over bytes the caller owns.
///
/// @invariant `m_headroom + m_len <= m_capacity`, and `m_data` points at
/// `storage.data() + m_headroom` while the header refers to its original
/// storage. `m_next` is either null or the next segment of the same packet.
///
/// @note Trivially copyable and value-initialized to an empty header, so a
/// caller can hold one in a pool slot or return it from `checked_mbuf`. Copying
/// it copies the header, not the packet.
class Mbuf
{
public:
    /// An empty header: no storage, no packet.
    ///
    /// @post `data()` is null, `len()`, `cap()` and `headroom()` are `0`
    constexpr Mbuf() noexcept = default;

    /// Wraps `storage`, reserving `headroom` bytes in front of the data.
    ///
    /// @param storage the bytes the packet lives in; not owned
    /// @param headroom the bytes reserved in front of the data, from `0` to
    /// `storage.size()`
    /// @param length the packet length, from `0` to `storage.size() - headroom`
    /// @pre `headroom + length <= storage.size()`
    /// @post `data() == storage.data() + headroom` and `cap() ==
    /// storage.size()`
    /// @note A violated precondition traps. Use `checked_mbuf` when the values
    /// came from outside the program; a storage too small for its own headroom
    /// is a programming error, not an input.
    explicit constexpr Mbuf(Span<u8> storage, usize headroom = 0,
                            usize length = 0) noexcept
    {
        if (headroom > storage.size() || length > storage.size() - headroom)
        {
            contract_violation();
        }
        m_data     = storage.data() + headroom;
        m_len      = length;
        m_capacity = storage.size();
        m_headroom = headroom;
    }

    /// @return the first byte of the packet; null only for an empty header
    /// @note The pointer does not extend the storage's lifetime, and a write
    /// past `len()` is outside the packet even when it is inside `cap()`.
    [[nodiscard]] constexpr auto data() noexcept -> u8*
    {
        return m_data;
    }

    /// @return the first byte of the packet; null only for an empty header
    [[nodiscard]] constexpr auto data() const noexcept -> u8 const*
    {
        return m_data;
    }

    /// @return the packet length in bytes, not counting the headroom
    [[nodiscard]] constexpr auto len() const noexcept -> usize
    {
        return m_len;
    }

    /// @return the size of the storage, headroom and packet included
    [[nodiscard]] constexpr auto cap() const noexcept -> usize
    {
        return m_capacity;
    }

    /// @return the bytes available in front of `data()` for `push_front`
    [[nodiscard]] constexpr auto headroom() const noexcept -> usize
    {
        return m_headroom;
    }

    /// @return the offloads set on this packet
    [[nodiscard]] constexpr auto flags() const noexcept -> Flags<Offload>
    {
        return m_flags;
    }

    /// @param flags the offloads to record on this packet
    constexpr auto set_flags(Flags<Offload> flags) noexcept -> Unit
    {
        m_flags = flags;
        return Unit{};
    }

    /// @return the next segment of a jumbo packet, or null at the end
    [[nodiscard]] constexpr auto next() noexcept -> Mbuf*
    {
        return m_next;
    }

    /// @return the next segment of a jumbo packet, or null at the end
    [[nodiscard]] constexpr auto next() const noexcept -> Mbuf const*
    {
        return m_next;
    }

    /// @param next the next segment, or null to end the chain
    /// @note Does not check for a cycle or for a segment that is already
    /// chained elsewhere; both are walk-time faults, stated in the file block.
    constexpr auto set_next(Mbuf* next) noexcept -> Unit
    {
        m_next = next;
        return Unit{};
    }

    /// Reserves `count` bytes at the front of the packet and returns them to
    /// fill.
    ///
    /// The data pointer moves back into the headroom and the length grows by
    /// `count`, so the bytes become the new front of the packet.
    ///
    /// @param count the number of bytes to prepend
    /// @return a view of the `count` new bytes, or `MbufError::NoHeadroom` when
    /// the headroom is shorter than `count` and the packet is unchanged
    /// @post on success, `len()` has grown by `count` and `headroom()` has
    /// shrunk by it
    [[nodiscard]] constexpr auto push_front(usize count) noexcept
        -> Result<Span<u8>, MbufError>
    {
        if (count > m_headroom)
        {
            return Result<Span<u8>, MbufError>::err(MbufError::NoHeadroom);
        }
        m_data     -= count;
        m_headroom -= count;
        m_len      += count;
        return Result<Span<u8>, MbufError>::ok(Span<u8>(m_data, count));
    }

    /// Strips `count` bytes off the front of the packet.
    ///
    /// The data pointer moves forward and the headroom grows by `count`, so the
    /// stripped bytes become available to a later `push_front`.
    ///
    /// @param count the number of bytes to strip, no more than `len()`
    /// @pre `count <= len()`
    /// @post `len()` has shrunk by `count` and `headroom()` has grown by it
    /// @note A violated precondition traps through `contract_violation`:
    /// reading past the packet is a programmer error, and there is no value to
    /// report.
    constexpr auto pop_front(usize count) noexcept -> Unit
    {
        if (count > m_len)
        {
            contract_violation();
        }
        m_data     += count;
        m_len      -= count;
        m_headroom += count;
        return Unit{};
    }

private:
    u8* m_data{};        ///< first byte of the packet; storage + headroom
    usize m_len{};       ///< packet bytes, not counting the headroom
    usize m_capacity{};  ///< the whole storage, headroom included
    usize m_headroom{};  ///< bytes in front of `m_data` available to prepend
    Flags<Offload> m_flags;  ///< offloads recorded for this packet
    Mbuf* m_next{};          ///< next segment of a jumbo packet, or null
};

/// Wraps `storage`, checking the headroom and length that came from outside.
///
/// @param storage the bytes the packet lives in; not owned
/// @param headroom the bytes reserved in front of the data
/// @param length the packet length
/// @return the header, or `MbufError::NoSpace` when `headroom + length` exceeds
/// `storage.size()`
/// @note A free function, not a static member: `Result<Mbuf, MbufError>` names
/// `Mbuf` while it is still incomplete inside the class body, and `constexpr`
/// requires that return type to be complete.
[[nodiscard]] constexpr auto checked_mbuf(Span<u8> storage, usize headroom,
                                          usize length) noexcept
    -> Result<Mbuf, MbufError>
{
    if (headroom > storage.size())
    {
        return Result<Mbuf, MbufError>::err(MbufError::NoSpace);
    }
    if (length > storage.size() - headroom)
    {
        return Result<Mbuf, MbufError>::err(MbufError::NoSpace);
    }
    return Result<Mbuf, MbufError>::ok(Mbuf(storage, headroom, length));
}
}  // namespace dreadstd::net
