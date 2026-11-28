#pragma once

/// @file nonzero.hpp
/// @brief An integer whose value is never zero.
///
/// The zero check is paid once, at construction, so a division or a ring size downstream needs no
/// branch; `sizeof` is `sizeof(T)` and the invariant lives in the constructor. **Default
/// construction is `1`**, the smallest legal value, so the type can be a `Result` payload; zero
/// would be faster to write and would break the invariant.
///
/// @unc The constructor rejects zero, but nothing re-checks the stored value
/// later, and `get()` hands the raw value back, so a caller can subtract past
/// zero with ordinary arithmetic — the invariant is about the stored value at
/// construction, not about every expression derived from it.

#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
/// Why `checked_nonzero` failed.
enum class NonZeroError : u8
{
    Zero  ///< the value was zero, which the type cannot represent
};

/// @tparam T an integer type
template<Integer T> class NonZero
{
public:
    /// The value default construction produces: the smallest legal one.
    static constexpr T k_default_value = static_cast<T>(1);

    /// Constructs the smallest legal value.
    ///
    /// @post `get() == k_default_value`
    constexpr NonZero() noexcept : m_value(k_default_value)
    {
    }

    /// @param value a nonzero value
    /// @pre `value != 0`
    /// @note The precondition is enforced: a zero traps through
    /// `contract_violation`, because every downstream use of a `NonZero` is
    /// allowed to assume it is safe to divide by. Use `checked_nonzero` when the
    /// value comes from outside the program.
    explicit constexpr NonZero(T value) noexcept : m_value(value)
    {
        if (value == T{})
        {
            contract_violation();
        }
    }

    /// @return the stored value, which is never zero
    [[nodiscard]] constexpr auto get() const noexcept -> T
    {
        return m_value;
    }

    /// @return whether both hold the same value
    [[nodiscard]] friend constexpr auto operator==(NonZero const&, NonZero const&) noexcept
        -> bool = default;

private:
    T m_value;  ///< invariant: never zero
};

/// @tparam T an integer type
/// @param value the candidate value
/// @return a `NonZero` holding `value`, or `NonZeroError::Zero`
/// @note A free function, not a member: `NonZero<T>::try_make` would have to
/// name `Result<NonZero<T>, NonZeroError>` while `NonZero` is still incomplete,
/// and `constexpr` requires that return type to be complete. Named after the
/// `checked_*` family because it is the checked way to build the type.
template<Integer T>
[[nodiscard]] constexpr auto checked_nonzero(T value) noexcept -> Result<NonZero<T>, NonZeroError>
{
    if (value == T{})
    {
        return Result<NonZero<T>, NonZeroError>::err(NonZeroError::Zero);
    }
    return Result<NonZero<T>, NonZeroError>::ok(NonZero<T>{value});
}
}  // namespace dreadstd::core
