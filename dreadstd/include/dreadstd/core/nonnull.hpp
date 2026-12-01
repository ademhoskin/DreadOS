#pragma once

/// @file nonnull.hpp
/// @brief A pointer whose value is never null.
///
/// The null check is paid once, at construction, so every downstream
/// dereference needs no branch; `sizeof` is `sizeof(T*)` and the invariant
/// lives in the constructor. A `NonNull<T>` says the pointer is not null; it
/// carries no ownership, so it says nothing about who owns the pointee or how
/// long it lives.
///
/// **Two ways in, one invariant.** The public constructor enforces the
/// precondition by trapping through `contract_violation()`, the same contract
/// `NonZero` has, so every downstream use may assume the pointer is safe to
/// dereference. `from` is the checked path for a pointer from outside the
/// program, returning the error arm instead of trapping.
///
/// @unc `from()` returns the pointer rather than a `NonNull` because `Result`
/// cannot carry a `NonNull`: it stores both arms and requires a
/// default-constructible payload, and this type deliberately has none. A caller
/// that wants the wrapper writes `if (auto r = NonNull<T>::from(p)) {
/// NonNull<T>{*r}; }`. A `NonNull` dangles exactly like the pointer it holds:
/// nothing extends a lifetime, and a non-null pointer to a dead object is still
/// dangling. Two `NonNull` objects can hold the same pointer: the type says
/// "not null", not "unique" or "exclusive". Nothing checks alignment,
/// provenance or that the pointee is alive; those are the pointer's own
/// conditions, unchanged.

#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
/// Why `NonNull::from` failed.
enum class NullError : u8
{
    Null,  ///< the pointer was null, which the type cannot represent
};

/// A pointer that is never null.
///
/// @tparam T the pointee type; may be const-qualified
///
/// @invariant `m_pointer != nullptr`
template<typename T> class NonNull
{
public:
    /// Wraps a pointer that is known not to be null.
    ///
    /// @param pointer the pointer to hold
    /// @pre `pointer != nullptr`
    /// @note The precondition is enforced: a null pointer traps through
    /// `contract_violation`, because every dereference of a `NonNull` may
    /// assume it is safe. Use `from` when the pointer comes from outside the
    /// program.
    /// @note Implicit conversion is not offered: a `T*` becomes a `NonNull`
    /// only by naming the type or the factory, so a null that slipped through
    /// cannot reach a `NonNull` parameter unnoticed.
    explicit constexpr NonNull(T* pointer) noexcept : m_pointer{pointer}
    {
        if (pointer == nullptr)
        {
            contract_violation();
        }
    }

    /// The checked way to build a `NonNull`.
    ///
    /// @param pointer the candidate pointer
    /// @return `ok(pointer)` when it is not null, `err(NullError::Null)`
    /// otherwise
    /// @note Returns the pointer rather than a `NonNull`: `Result` requires a
    /// default-constructible payload and this type deliberately has none, so
    /// the caller wraps the pointer.
    [[nodiscard]] static constexpr auto from(T* pointer) noexcept
        -> Result<T*, NullError>
    {
        if (pointer == nullptr)
        {
            return Result<T*, NullError>::err(NullError::Null);
        }
        return Result<T*, NullError>::ok(pointer);
    }

    /// @return the stored pointer, which is never null
    [[nodiscard]] constexpr auto get() const noexcept -> T*
    {
        return m_pointer;
    }

    /// @return the pointee
    /// @pre the pointer is valid for a `T`; being non-null is not the same as
    /// being alive
    [[nodiscard]] constexpr auto operator*() const noexcept -> T&
    {
        return *m_pointer;
    }

    /// @return the stored pointer, for member access
    [[nodiscard]] constexpr auto operator->() const noexcept -> T*
    {
        return m_pointer;
    }

    /// @return whether both hold the same pointer
    [[nodiscard]] friend constexpr auto operator==(NonNull, NonNull) noexcept
        -> bool = default;

private:
    T* m_pointer;  ///< invariant: never null
};
}  // namespace dreadstd::core
