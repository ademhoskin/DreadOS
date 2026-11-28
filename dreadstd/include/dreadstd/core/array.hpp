#pragma once

/// @file array.hpp
/// @brief A fixed-extent aggregate holding exactly N live elements.
///
/// `Array<T, N>` is an aggregate — no user-declared constructor, destructor or assignment — so it
/// is brace-initialisable, `constinit`-able and usable in a `static_assert`. Its elements are
/// destroyed exactly once, as an ordinary array rather than storage a destructor walks. The name
/// mirrors `std::array`.
///
/// **Bounds (D3).** `operator[]` is unchecked, since a bounds branch per access is what the fast
/// path avoids; `at()` is the checked accessor and traps in every build, release included.
///
/// @unc An out-of-range index handed to `operator[]`: that is undefined behaviour
/// and no build diagnoses it. A `data()` pointer that outlives the `Array`: the
/// pointer is raw and carries no owner, so nothing here notices a stale one. Nor
/// is an element that is only partially initialised by the caller's braces -- the
/// remaining elements are value-initialised, which is not what a caller who forgot
/// one usually meant.

#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
/// @tparam T the element type; must be destructible, and must be default
/// constructible only if the `Array` itself is default-initialised
/// @tparam N the element count; required to be nonzero
///
/// @note Every accessor is `constexpr` and `noexcept`, so the type is usable in a
/// constant expression and carries no failure path of its own.
template<typename T, usize N> struct Array
{
    static_assert(N > 0, "an array holds at least one element; a possibly-empty view is a Span");

    T values[N];  ///< exactly `N` live elements, in declaration order

    /// @return the element count, which is the extent `N`
    [[nodiscard]] constexpr auto size() const noexcept -> usize
    {
        return N;
    }

    /// @return a pointer to the first element; never null
    [[nodiscard]] constexpr auto data() noexcept -> T*
    {
        return values;
    }

    /// @return a pointer to the first element; never null
    [[nodiscard]] constexpr auto data() const noexcept -> T const*
    {
        return values;
    }

    /// @param index the element index
    /// @return the element
    /// @pre `index < N`
    /// @warning Unchecked: no branch in any build. Use `at()` when the bound is
    /// not already proven.
    [[nodiscard]] constexpr auto operator[](usize index) noexcept -> T&
    {
        return span()[index];
    }

    /// @param index the element index
    /// @return the element
    /// @pre `index < N`
    /// @warning Unchecked: no branch in any build. Use `at()` when the bound is
    /// not already proven.
    [[nodiscard]] constexpr auto operator[](usize index) const noexcept -> T const&
    {
        return span()[index];
    }

    /// @param index the element index
    /// @return the element
    /// @pre `index < N`
    /// @note The precondition is enforced with an unconditional trap: `at()` traps
    /// in every build, not only when `NDEBUG` is absent.
    [[nodiscard]] constexpr auto at(usize index) noexcept -> T&
    {
        if (index >= N)
        {
            contract_violation();
        }
        return span()[index];
    }

    /// @param index the element index
    /// @return the element
    /// @pre `index < N`
    /// @note The precondition is enforced with an unconditional trap: `at()` traps
    /// in every build, not only when `NDEBUG` is absent.
    [[nodiscard]] constexpr auto at(usize index) const noexcept -> T const&
    {
        if (index >= N)
        {
            contract_violation();
        }
        return span()[index];
    }

    /// @return the first element
    /// @pre `N > 0`, which the type requires
    [[nodiscard]] constexpr auto front() noexcept -> T&
    {
        return values[0];
    }

    /// @return the first element
    /// @pre `N > 0`, which the type requires
    [[nodiscard]] constexpr auto front() const noexcept -> T const&
    {
        return values[0];
    }

    /// @return the last element
    /// @pre `N > 0`, which the type requires
    [[nodiscard]] constexpr auto back() noexcept -> T&
    {
        return values[N - 1];
    }

    /// @return the last element
    /// @pre `N > 0`, which the type requires
    [[nodiscard]] constexpr auto back() const noexcept -> T const&
    {
        return values[N - 1];
    }

    /// @return an iterator to the first element, for range-`for`
    [[nodiscard]] constexpr auto begin() noexcept -> T*
    {
        return values;
    }

    /// @return an iterator to the first element, for range-`for`
    [[nodiscard]] constexpr auto begin() const noexcept -> T const*
    {
        return values;
    }

    /// @return an iterator one past the last element, for range-`for`
    [[nodiscard]] constexpr auto end() noexcept -> T*
    {
        return span().end();
    }

    /// @return an iterator one past the last element, for range-`for`
    [[nodiscard]] constexpr auto end() const noexcept -> T const*
    {
        return span().end();
    }

private:
    /// @return a view over the fixed extent, so indexing happens in `Span`
    [[nodiscard]] constexpr auto span() noexcept -> Span<T>
    {
        return Span<T>(values, N);
    }

    /// @return a view over the fixed extent, so indexing happens in `Span`
    [[nodiscard]] constexpr auto span() const noexcept -> Span<T const>
    {
        return Span<T const>(values, N);
    }
};
}  // namespace dreadstd::core
