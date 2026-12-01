#pragma once

/// @file addr.hpp
/// @brief Typed addresses: physical, virtual, byte offset, and page frame
/// number.
///
/// Each space is a distinct type over a `u64`, so passing one where another
/// belongs fails to compile rather than surfacing far from the call. Within one
/// space the operators are `+`/`-` by `ByteOffset`, `address - address ->
/// ByteOffset` and comparison; adding two addresses, scaling and cross-space
/// comparison are unit errors the types refuse. `Pfn` counts frames, so byte
/// arithmetic on it is refused and `Pfn` -> `PhysAddr` needs the page size, the
/// frame allocator's policy, not this header's.
///
/// @unc Arithmetic is wrapping `u64` arithmetic: an offset past the top of the
/// space, or subtracting two addresses in the wrong order, produces a wrapped
/// value rather than a trap or a `Result`. Alignment is not tracked either,
/// since the space does not say what the address must be a multiple of, so
/// `align_up` on the raw value is the caller's step. Nothing checks that a
/// value built by `from_u64` is a legal member of its space: a `PhysAddr`
/// holding a non-canonical value is still a `PhysAddr`.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::mm
{
using dreadstd::core::detail::is_same_v;
using dreadstd::core::u64;
/// Tags the physical address space: an address the CPU sends to memory.
struct PhysSpace
{
};

/// Tags the virtual address space: an address the active page tables translate.
struct VirtSpace
{
};

/// Tags a byte displacement: a distance between two addresses, not a location.
struct OffsetSpace
{
};

/// Tags the frame-number space: the unit is a page frame, not a byte.
struct FrameSpace
{
};

/// A tag naming one of the four address spaces.
///
/// @tparam Space the candidate type
template<typename Space>
concept AddressSpace = is_same_v<Space, PhysSpace> ||
                       is_same_v<Space, VirtSpace> ||
                       is_same_v<Space, OffsetSpace> ||
                       is_same_v<Space, FrameSpace>;

/// A space whose unit is a byte, so a `ByteOffset` can displace it.
///
/// `FrameSpace` is excluded on purpose: a `Pfn` counts frames, and adding a
/// byte count to a frame count is the unit error the types exist to refuse.
///
/// @tparam Space the candidate type
template<typename Space>
concept ByteAddressedSpace =
    AddressSpace<Space> && !is_same_v<Space, FrameSpace>;

/// A `u64` carrying the address space it belongs to.
///
/// @tparam Space one of the four tags; the aliases below name the
/// instantiations
///
/// @note One template, not four classes: the space is a parameter, so a helper
/// can be written once over `BasicAddr<Space>`, while the compiler still
/// refuses to mix two spaces because two spaces are two types.
template<AddressSpace Space> class BasicAddr
{
public:
    /// The zero value of the space.
    constexpr BasicAddr() noexcept = default;

    /// Builds an address from the integer it is stored as.
    ///
    /// @param value the raw value; the caller asserts it belongs to `Space`
    /// @return an address holding `value`
    /// @note A named function rather than a constructor, so the conversion
    /// cannot happen by accident: every conversion spells the type it produces.
    [[nodiscard]] static constexpr auto from_u64(u64 value) noexcept
        -> BasicAddr
    {
        return BasicAddr{value};
    }

    /// @return the stored value; the caller chose the space by choosing the
    /// type it asked
    [[nodiscard]] constexpr auto to_u64() const noexcept -> u64
    {
        return m_value;
    }

private:
    explicit constexpr BasicAddr(u64 value) noexcept : m_value{value}
    {
    }

    u64 m_value{};  ///< the address, in the unit of `Space`
};

/// A physical address.
using PhysAddr = BasicAddr<PhysSpace>;

/// A virtual address.
using VirtAddr = BasicAddr<VirtSpace>;

/// A byte displacement: the distance between two byte-addressed values.
using ByteOffset = BasicAddr<OffsetSpace>;

/// A page frame number.
///
/// The unit is a frame, not a byte: `Pfn::from_u64(3)` names the fourth frame,
/// whatever the page size is. Turning one into a `PhysAddr` needs the page
/// size, and that policy is deliberately absent, since the frame allocator that
/// owns the mapping is the caller's, not this header's.
using Pfn = BasicAddr<FrameSpace>;

/// Advances an address by a byte displacement.
///
/// @tparam Space a byte-addressed space
/// @param address the address to advance
/// @param offset the displacement
/// @return the address `offset` bytes after `address`
/// @note Wraps modulo 2^64 when the result leaves the range of `u64`.
template<ByteAddressedSpace Space>
[[nodiscard]] constexpr auto operator+(BasicAddr<Space> address,
                                       ByteOffset offset) noexcept
    -> BasicAddr<Space>
{
    return BasicAddr<Space>::from_u64(address.to_u64() + offset.to_u64());
}

/// Moves an address back by a byte displacement.
///
/// @tparam Space a byte-addressed space
/// @param address the address to move back
/// @param offset the displacement
/// @return the address `offset` bytes before `address`
/// @note Wraps modulo 2^64 when `offset` is larger than `address`.
template<ByteAddressedSpace Space>
[[nodiscard]] constexpr auto operator-(BasicAddr<Space> address,
                                       ByteOffset offset) noexcept
    -> BasicAddr<Space>
{
    return BasicAddr<Space>::from_u64(address.to_u64() - offset.to_u64());
}

/// Measures the distance from one address to another in the same space.
///
/// @tparam Space a byte-addressed space other than `OffsetSpace`
/// @param lhs the left address
/// @param rhs the right address
/// @return the byte displacement from `rhs` to `lhs`
/// @note A negative distance is not representable: when `rhs > lhs` the result
/// wraps to a huge positive `ByteOffset`, because the storage is unsigned. A
/// caller that cannot order its operands checks the order first.
///
/// @note `OffsetSpace` is excluded because `ByteOffset - ByteOffset` already
/// means "back up by a displacement", through the operator above, and a second
/// `operator-` with the same parameter list would make the call ambiguous. The
/// two meanings coincide there: the result is a `ByteOffset` either way.
/// `FrameSpace` is excluded because a difference of frame numbers is a frame
/// count, not a byte offset.
template<AddressSpace Space>
    requires ByteAddressedSpace<Space> && (!is_same_v<Space, OffsetSpace>)
[[nodiscard]] constexpr auto operator-(BasicAddr<Space> lhs,
                                       BasicAddr<Space> rhs) noexcept
    -> ByteOffset
{
    return ByteOffset::from_u64(lhs.to_u64() - rhs.to_u64());
}

/// @param lhs the left address
/// @param rhs the right address
/// @return whether both name the same address in the same space
template<AddressSpace Space>
[[nodiscard]] constexpr auto operator==(BasicAddr<Space> lhs,
                                        BasicAddr<Space> rhs) noexcept -> bool
{
    return lhs.to_u64() == rhs.to_u64();
}

/// @param lhs the left address
/// @param rhs the right address
/// @return whether the two name different addresses in the same space
template<AddressSpace Space>
[[nodiscard]] constexpr auto operator!=(BasicAddr<Space> lhs,
                                        BasicAddr<Space> rhs) noexcept -> bool
{
    return lhs.to_u64() != rhs.to_u64();
}

/// @param lhs the left address
/// @param rhs the right address
/// @return whether `lhs` is the lower address, by stored value
template<AddressSpace Space>
[[nodiscard]] constexpr auto operator<(BasicAddr<Space> lhs,
                                       BasicAddr<Space> rhs) noexcept -> bool
{
    return lhs.to_u64() < rhs.to_u64();
}

/// @param lhs the left address
/// @param rhs the right address
/// @return whether `lhs` is the lower address or the same one
template<AddressSpace Space>
[[nodiscard]] constexpr auto operator<=(BasicAddr<Space> lhs,
                                        BasicAddr<Space> rhs) noexcept -> bool
{
    return lhs.to_u64() <= rhs.to_u64();
}

/// @param lhs the left address
/// @param rhs the right address
/// @return whether `lhs` is the higher address, by stored value
template<AddressSpace Space>
[[nodiscard]] constexpr auto operator>(BasicAddr<Space> lhs,
                                       BasicAddr<Space> rhs) noexcept -> bool
{
    return lhs.to_u64() > rhs.to_u64();
}

/// @param lhs the left address
/// @param rhs the right address
/// @return whether `lhs` is the higher address or the same one
template<AddressSpace Space>
[[nodiscard]] constexpr auto operator>=(BasicAddr<Space> lhs,
                                        BasicAddr<Space> rhs) noexcept -> bool
{
    return lhs.to_u64() >= rhs.to_u64();
}
}  // namespace dreadstd::mm
