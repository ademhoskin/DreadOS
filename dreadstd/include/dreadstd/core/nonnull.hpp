#pragma once

/// @file nonnull.hpp
/// @brief A pointer whose value is never null.
///
/// The null check is paid once, at construction, so every dereference downstream needs no branch;
/// `sizeof` is `sizeof(T*)` and the invariant lives in the constructor. `NonNull<T>` wraps exactly
/// one `T*` and carries no ownership: it says the pointer is not null, not who owns what it points
/// at and not how long that object lives.
///
/// **Two ways in, one invariant.** The public constructor enforces the precondition by trapping
/// through `contract_violation()`, the same contract `NonZero` has: every downstream use is allowed
/// to assume the pointer is safe to dereference. `from` is the checked path for a pointer that came
/// from outside the program, and returns the error arm instead of trapping.
///
/// **`from` returns a pointer, not a `NonNull`.** `Result<T, E>` stores both arms and so requires a
/// default-constructible payload, and this type deliberately has no default constructor: there is
/// no non-null value to default to. A caller that wants the wrapper after the check writes
/// `if (auto r = NonNull<T>::from(p)) { NonNull<T>{*r}; }`.
///
/// @unc `from()` returns the pointer rather than a `NonNull`
/// because `Result` cannot carry a `NonNull`; a caller that wants the wrapper
/// writes `if (auto r = NonNull<T>::from(p)) { NonNull<T>{*r}; }`. A `NonNull`
/// dangles exactly like the pointer it holds: nothing here extends a lifetime,
/// and a non-null pointer to a dead object is still a dangling pointer. Two
/// `NonNull` objects can hold the same pointer: the type says "not null", not
/// "unique" and not "exclusive". Nothing checks alignment, provenance or that
/// the pointee is alive; those are the pointer's own conditions, unchanged.

#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
/// Why `NonNull::from` failed.
enum class NullError : u8
{
    Null  ///< the pointer was null, which the type cannot represent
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
    /// `contract_violation`, because every dereference of a `NonNull` is
    /// allowed to assume it is safe. Use `from` when the pointer comes from
    /// outside the program.
    /// @note Implicit conversion is not offered: a `T*` becomes a `NonNull`
    /// only by naming the type or the factory, so a null that slipped through
    /// cannot reach a parameter of type `NonNull` unnoticed.
    explicit constexpr NonNull(T* pointer) noexcept : m_pointer(pointer)
    {
        if (pointer == nullptr)
        {
            contract_violation();
        }
    }

    /// The checked way to build a `NonNull`.
    ///
    /// @param pointer the candidate pointer
    /// @return `ok(pointer)` when it is not null, `err(NullError::Null)` otherwise
    /// @note Returns the pointer rather than a `NonNull`: `Result` requires a
    /// default-constructible payload and this type deliberately has none. The
    /// caller wraps the returned pointer in a `NonNull`.
    [[nodiscard]] static constexpr auto from(T* pointer) noexcept -> Result<T*, NullError>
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
    [[nodiscard]] friend constexpr auto operator==(NonNull, NonNull) noexcept -> bool = default;

private:
    T* m_pointer;  ///< invariant: never null
};
}  // namespace dreadstd::core
