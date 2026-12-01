#pragma once

/// @file flags.hpp
/// @brief A set of enumerators of one enumeration, stored in one word.
///
/// A register or flag word needs several enumerators at once, which an
/// enumeration refuses to combine. `Flags<E>` is the underlying unsigned word
/// with the type attached, so permission bits cannot reach a page-table entry
/// or be compared against a bare integer.
///
/// **The convention it cannot check:** each enumerator is a mask, one bit or a
/// named combination, and C++23 has no reflection, so a mis-numbered enumerator
/// is a documented bug rather than a compile error. `contains` is all-of, the
/// only definition that stays correct for a combination.
///
/// **Layout:** one member of the enumeration's underlying type, so `sizeof` and
/// `alignof` are the enumeration's. Asserted in `tests/layout.cpp`, because a
/// class-scope `static_assert` on `sizeof` cannot name the type it is inside.
///
/// @unc `from_bits` accepts a word whose bits name no enumerator, because a
/// device register reads whatever it reads, reserved bits included, and nothing
/// here validates a set against the enumeration. There is no `~Flags`:
/// complementing needs "every valid bit", which the enumeration does not name,
/// so `without` is the spelling for clearing. There is no implicit conversion
/// to the integer and no `operator bool`; the exits are `underlying()`, `any()`
/// and `none()`.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
using dreadstd::core::detail::is_enum_v;
using dreadstd::core::detail::is_same_v;
using dreadstd::core::usize;
using dreadstd::core::detail::is_unsigned_v;
using dreadstd::core::detail::underlying_type_t;
/// An enumeration whose enumerators are masks and whose underlying type is
/// unsigned.
///
/// The order of the two terms matters: an enumeration is not integral, so
/// `is_unsigned_v<E>` is false for every enum and the signedness must be asked
/// of the underlying type. A signed underlying type is refused, since a mask
/// that can be negative contradicts what the type is for. Declare `: unsigned`:
/// a scoped enumeration without one is `int` and is refused, while an unscoped
/// one takes the compiler's pick and may be accepted by accident.
///
/// @tparam E the candidate type
template<typename E>
concept FlagEnum = is_enum_v<E> && is_unsigned_v<underlying_type_t<E>>;

/// A set of enumerators of `E`, one bit per enumerator, stored in one word.
///
/// Construct from enumerators, as `Flags{Perm::read, Perm::write}`, or combine
/// sets with `|` and
/// `&`. A single enumerator converts implicitly, which lets `perms |=
/// Perm::write` read as one statement.
///
/// @tparam E the enumeration; see `FlagEnum`
///
/// @note The non-mutating operators are free functions written over the public
/// surface
/// (`from_bits`, `underlying`), so they cannot reach the storage; ADL finds
/// them because `Flags` lives in this namespace.
///
/// @note Every member is declared and not defined here; the bodies are the
/// implementation. An absent body also means an unfinished header cannot link
/// by accident.
template<FlagEnum E> class Flags
{
public:
    /// The unsigned word the set is stored in: the enumeration's own underlying
    /// type, so an `enum class Reg : u8` gives a one-byte `Flags`.
    using bits_type = underlying_type_t<E>;

    /// The empty set.
    constexpr Flags() noexcept = default;

    /// A set holding one enumerator.
    ///
    /// @param flag the enumerator to include
    /// @post `contains(flag)`
    /// @note Implicit on purpose: `perms |= Perm::write` and `perms &
    /// Perm::read` need the conversion, and widening one enumerator to a set
    /// cannot lose information.
    constexpr Flags(E flag) noexcept : m_bits{static_cast<bits_type>(flag)}
    {
    }

    /// A set holding several enumerators.
    ///
    /// @param flags the enumerators to include, two or more, all of `E`
    /// @post `contains(flags...)` for every argument
    /// @note `explicit` because a set of enumerators is constructed, never
    /// converted into; the single-argument constructor above is the conversion.
    /// This exists because `E | E` cannot compile: the operators are free
    /// functions taking `Flags`, and a scoped enumeration in another namespace
    /// does not reach them by ADL.
    template<typename... Fs>
        requires (sizeof...(Fs) > 1) && (is_same_v<Fs, E> && ...)
    constexpr explicit Flags(Fs... flags) noexcept
        : m_bits{static_cast<bits_type>((static_cast<bits_type>(flags) | ...))}
    {
    }

    /// The set whose bits are `bits`.
    ///
    /// @param bits the word to adopt, including bits that name no enumerator
    /// @return a set carrying exactly `bits`
    /// @note The boundary for a value from a device, a wire format or a saved
    /// configuration: those can hold reserved bits, so this does not mask them
    /// away. `underlying()` returns the word.
    [[nodiscard]] static constexpr auto from_bits(bits_type bits) noexcept
        -> Flags
    {
        Flags set{};
        set.m_bits = bits;
        return set;
    }

    /// @return the word, as the enumeration's underlying type
    [[nodiscard]] constexpr auto underlying() const noexcept -> bits_type
    {
        return m_bits;
    }

    /// @param flag the enumerator, or combination, to look for
    /// @return whether every bit of `flag` is set
    /// @note All-of, not any-of: `contains(Perm::rw)` asks for both halves, the
    /// question that stays correct for a named combination. Use `any` to ask
    /// whether the set is empty.
    [[nodiscard]] constexpr auto contains(E flag) const noexcept -> bool
    {
        return (m_bits & static_cast<bits_type>(flag)) ==
               static_cast<bits_type>(flag);
    }

    /// @return whether at least one bit is set
    [[nodiscard]] constexpr auto any() const noexcept -> bool
    {
        return m_bits != bits_type{};
    }

    /// @return whether no bit is set
    [[nodiscard]] constexpr auto none() const noexcept -> bool
    {
        return m_bits == bits_type{};
    }

    /// @param flag the enumerator to include
    /// @return this set with `flag` added
    [[nodiscard]] constexpr auto with(E flag) const noexcept -> Flags
    {
        return from_bits(
            static_cast<bits_type>(m_bits | static_cast<bits_type>(flag)));
    }

    /// @param flag the enumerator to remove
    /// @return this set with `flag` cleared
    /// @note The spelling that replaces `set & ~flag`, which cannot exist
    /// without an all-mask.
    [[nodiscard]] constexpr auto without(E flag) const noexcept -> Flags
    {
        return from_bits(static_cast<bits_type>(
            static_cast<usize>(m_bits) &
            ~static_cast<usize>(static_cast<bits_type>(flag))));
    }

    /// @param rhs the set to add
    /// @return `*this` after the union
    constexpr auto operator|=(Flags rhs) noexcept -> Flags&
    {
        m_bits |= rhs.m_bits;
        return *this;
    }

    /// @param rhs the set to keep
    /// @return `*this` after the intersection
    constexpr auto operator&=(Flags rhs) noexcept -> Flags&
    {
        m_bits &= rhs.m_bits;
        return *this;
    }

private:
    bits_type m_bits{};  ///< every set bit should name an enumerator of `E`
};

/// @param lhs the left set
/// @param rhs the right set
/// @return every bit set in either
template<FlagEnum E>
[[nodiscard]] constexpr auto operator|(Flags<E> lhs, Flags<E> rhs) noexcept
    -> Flags<E>
{
    return Flags<E>::from_bits(
        static_cast<Flags<E>::bits_type>(lhs.underlying() | rhs.underlying()));
}

/// @param lhs the left set
/// @param rhs the right set
/// @return the bits set in both
template<FlagEnum E>
[[nodiscard]] constexpr auto operator&(Flags<E> lhs, Flags<E> rhs) noexcept
    -> Flags<E>
{
    return Flags<E>::from_bits(
        static_cast<Flags<E>::bits_type>(lhs.underlying() & rhs.underlying()));
}

/// @param lhs the left set
/// @param flag the enumerator to add
/// @return every bit set in either
/// @note A separate overload rather than an implicit conversion: a function
/// template deduces before it converts, so `set | Perm::write` cannot reach the
/// `(Flags, Flags)` form above.
template<FlagEnum E>
[[nodiscard]] constexpr auto operator|(Flags<E> lhs, E flag) noexcept
    -> Flags<E>
{
    return Flags<E>::from_bits(static_cast<Flags<E>::bits_type>(
        lhs.underlying() | static_cast<Flags<E>::bits_type>(flag)));
}

/// @param flag the enumerator to add
/// @param rhs the right set
/// @return every bit set in either
template<FlagEnum E>
[[nodiscard]] constexpr auto operator|(E flag, Flags<E> rhs) noexcept
    -> Flags<E>
{
    return Flags<E>::from_bits(static_cast<Flags<E>::bits_type>(
        static_cast<Flags<E>::bits_type>(flag) | rhs.underlying()));
}

/// @param lhs the left set
/// @param flag the enumerator to keep
/// @return the bits set in both
template<FlagEnum E>
[[nodiscard]] constexpr auto operator&(Flags<E> lhs, E flag) noexcept
    -> Flags<E>
{
    return Flags<E>::from_bits(static_cast<Flags<E>::bits_type>(
        lhs.underlying() & static_cast<Flags<E>::bits_type>(flag)));
}

/// @param lhs the left set
/// @param rhs the right set
/// @return whether both hold the same bits
template<FlagEnum E>
[[nodiscard]] constexpr auto operator==(Flags<E> lhs, Flags<E> rhs) noexcept
    -> bool
{
    return lhs.underlying() == rhs.underlying();
}

/// Lets `Flags{a, b}` deduce the enumeration from its arguments: `E` appears
/// only in the constraint of the pack constructor, so the implicit guide has
/// nothing to deduce it from.
///
/// @tparam E the enumeration, deduced from the first argument
/// @tparam Fs the remaining arguments, checked against `E`
template<typename E, typename... Fs>
    requires (sizeof...(Fs) >= 1) && (is_same_v<Fs, E> && ...)
Flags(E, Fs...) -> Flags<E>;
}  // namespace dreadstd::core
