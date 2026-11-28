#pragma once

/// @file byte_cast.hpp
/// @brief An object viewed as its bytes, and a value's bits reinterpreted.
///
/// This header is the only place under `include/dreadstd/` where `reinterpret_cast` is allowed:
/// `check-reinterpret` fails the build elsewhere, so every byte-level reinterpretation has one site
/// to audit.
///
/// **`as_byte_span` is a view, not a copy:** a `Span<u8>` aliasing the argument's object
/// representation, with no allocation, `memcpy`, buffer or lifetime extension, so the bytes live as
/// long as the object. `as_const_byte_span` is the read-only view.
///
/// **Two names, not an overload pair.** A `T const&` overload would take writability from the
/// argument's cv-qualification, invisible at the call site; a separate name puts that choice in the
/// callee, the rule `Span`'s converting constructor follows, which only ever adds `const`.
///
/// **`bit_cast` copies through the compiler's builtin:** same size, trivially copyable both sides,
/// `constexpr` so a bit pattern can be a `static_assert`, no `memcpy`/`union` punning. Only
/// `bit_cast` is `constexpr`: `reinterpret_cast` is not allowed in a constant expression, so a byte
/// view never is, and nothing here gates the builtin's codegen.
///
/// @unc Writing through the writable view can break the
/// object's invariant: nothing stops a caller storing `2` in the byte of a `bool`,
/// or a trap representation in a pointer, and the type that owns the bytes does not
/// follow the span. The writable view also exposes padding bytes, which are
/// indeterminate — reading them is not a value, and copying them into a buffer that
/// leaves the process is an information leak this header does not scrub. Neither
/// function checks that the object is alive: a view of a dead object aliases
/// recycled storage, and nothing here can tell. `bit_cast` copies padding too, so
/// a result built from an operand with indeterminate padding has indeterminate
/// padding of its own; in a constant expression the compiler rejects reading those
/// bytes, outside one it is silent. Nothing here checks alignment or byte order:
/// the bytes are laid out as the host lays them out, so a value read out of a byte
/// span is host-order and `endian.hpp` is the header for a wire format.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
using dreadstd::core::detail::is_same_v;
using dreadstd::core::detail::is_trivially_copyable_v;
using dreadstd::core::detail::remove_cv_t;
/// A type whose object representation can be viewed as bytes.
///
/// Trivially copyable is what makes the view mean anything: the bytes are the
/// value, with no pointer to storage elsewhere that a copy would fail to follow and
/// no destructor that a byte view would let a caller skip.
///
/// cv-qualified types are refused by the constraint rather than by an error at the
/// cast site. The writable view must not accept a `const` object, `reinterpret_cast`
/// cannot carry `volatile` through to `u8`, and a refusal in overload resolution
/// names the requirement where a diagnostic inside a body would bury it.
///
/// @tparam T the candidate type
template<typename T>
concept ByteViewable = is_trivially_copyable_v<T> && is_same_v<T, remove_cv_t<T>>;

/// Views `value` as a writable span of its own bytes.
///
/// @tparam T the object type; see `ByteViewable`
/// @param value the object to view, which must outlive the span
/// @return a view of the `sizeof(T)` bytes starting at `&value`
/// @note A view, not a copy: writing through the result writes `value`.
/// @note Not `constexpr`: a `reinterpret_cast` cannot appear in a constant
/// expression, so this can never run at compile time.
template<ByteViewable T> [[nodiscard]] auto as_byte_span(T& value) noexcept -> Span<u8>
{
    return Span<u8>{reinterpret_cast<u8*>(&value), sizeof(T)};
}

/// Views `value` as a read-only span of its bytes.
///
/// @tparam T the object type; see `ByteViewable`
/// @param value the object to view, which must outlive the span
/// @return a view of the `sizeof(T)` bytes starting at `&value`
/// @note The read-only spelling is a separate function, not an overload, so the
/// call site says which view it asked for; see the `@file` block.
/// @note Accepts a `const` object, because `Span` only ever adds `const` and a
/// read-only view of one is well formed.
template<ByteViewable T>
[[nodiscard]] auto as_const_byte_span(T const& value) noexcept -> Span<u8 const>
{
    return Span<u8 const>{reinterpret_cast<u8 const*>(&value), sizeof(T)};
}

/// Refuses a writable byte view of a `Span`.
///
/// @note The read-only `Span` overload below views the elements' bytes, so a
/// writable `Span` argument must not silently fall back to the `T&` overload and
/// view the span descriptor's two words. `Span` only ever adds `const` and no
/// writable element view exists, so the writable spelling is refused instead.
/// @note Deleted rather than constrained: a `requires` clause that fails falls
/// back to the `T&` overload, while the deleted overload is the exact match.
template<typename T> auto as_byte_span(Span<T>) -> void = delete;

/// Views the elements of `view` as a read-only span of their bytes.
///
/// @tparam T the element type; may be const-qualified
/// @param view the span whose elements are viewed, which must outlive the result
/// @return a view of the `view.size_bytes()` bytes starting at `view.data()`
/// @note An overload of `as_const_byte_span`, not a third name: for a span the
/// caller means the elements' bytes, never the two words a `Span` itself is, and
/// this overload is the more specialized of the two so it wins for a span
/// argument. The `T const&` form never sees a span in practice.
/// @note A view, not a copy, and not `constexpr`, for the reasons on the
/// `T const&` form above.
template<typename T> [[nodiscard]] auto as_const_byte_span(Span<T> view) noexcept -> Span<u8 const>
{
    static_assert(is_trivially_copyable_v<remove_cv_t<T>> &&
                      (is_same_v<T, remove_cv_t<T>> || is_same_v<T, remove_cv_t<T> const>),
                  "as_const_byte_span(Span<T>): the element type must be trivially copyable and "
                  "at most const-qualified");
    return Span<u8 const>{reinterpret_cast<u8 const*>(view.data()), view.size_bytes()};
}

/// A pointer to `T` at an integer address.
///
/// @tparam T the pointee type; trivially copyable
/// @param address the address as an integer
/// @return a pointer to `T` at `address`
/// @pre `address` is a valid mapping for a `T`, aligned to `alignof(T)`
/// @note The one integer-to-pointer conversion in the library, and the reason the
/// cast gate has exactly one site: device registers and page tables arrive as
/// numbers, and every one of them should look like this call. Not `constexpr`: an
/// integer-to-pointer conversion is not a constant expression.
template<ByteViewable T> [[nodiscard]] auto from_address(usize address) noexcept -> T*
{
    return reinterpret_cast<T*>(address);
}

/// Reinterprets the bits of `source` as a `To`.
///
/// @tparam To the destination type; trivially copyable, and the same size as `From`
/// @tparam From the source type, deduced from the argument
/// @param source the value whose bits are copied
/// @return a `To` whose object representation is the object representation of
/// `source`; the identity when `To` and `From` are the same type
/// @note A value copy, not a view: the result is independent of `source` after the
/// call, and neither type needs to be an lvalue.
/// @note `constexpr`, so a bit pattern is checkable in a `static_assert`. That is
/// also where padding shows itself: reading indeterminate bytes is ill-formed in a
/// constant expression, so a `bit_cast` of a padded type fails there and nowhere
/// else.
template<typename To, ByteViewable From>
    requires ByteViewable<To> && (sizeof(To) == sizeof(From))
[[nodiscard]] constexpr auto bit_cast(From const& source) noexcept -> To
{
    return __builtin_bit_cast(To, source);
}
}  // namespace dreadstd::core
