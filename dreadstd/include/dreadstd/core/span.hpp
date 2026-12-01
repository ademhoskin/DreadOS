#pragma once

/// @file span.hpp
/// @brief A non-owning view over contiguous memory.
///
/// A `Span<T>` is a pointer and a length: it does not own, allocate or extend
/// lifetime, so the caller keeps the memory alive, and `operator[]` is
/// unchecked because a branch per access is what the fast path avoids. `first`
/// and `subspan` do trap: they are called where a view sliced too far is a
/// security bug, and one compare per slice is affordable.
///
/// @unc A span that outlives its buffer: nothing here tracks lifetime; that is
/// what `Handle` ownership plus disciplined borrowing is for. The pointer/count
/// constructor also does not check that a null pointer comes with a zero count,
/// and `size_bytes` does not check its multiplication for overflow. Both are
/// the caller's invariant, stated on the constructor and not paid for on every
/// construction.

#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
using dreadstd::core::detail::is_same_v;
/// @tparam T the element type; may be const-qualified
template<typename T> class Span
{
public:
    /// An empty view.
    constexpr Span() noexcept = default;

    /// @param data the first element; may be null only when `count` is 0
    /// @param count the number of elements
    constexpr Span(T* data, usize count) noexcept : m_data{data}, m_count{count}
    {
    }

    /// Views the same storage through a more-const element type.
    ///
    /// @tparam U the source element type; `T` must be `U const`
    /// @param other the view to convert
    /// @note Only adds const. Dropping const would let a `Span<T const>` write
    /// through a view of a const object, so that direction does not exist.
    template<typename U>
        requires is_same_v<T, U const>
    constexpr Span(Span<U> const& other) noexcept
        : m_data{other.data()}, m_count{other.size()}
    {
    }

    /// Views a whole array.
    ///
    /// @tparam N the array length
    /// @param array the array to view
    template<usize N>
    constexpr Span(T (&array)[N]) noexcept : m_data{array}, m_count{N}
    {
    }

    /// @return the stored pointer; null only for a default-constructed view
    [[nodiscard]] constexpr auto data() const noexcept -> T*
    {
        return m_data;
    }

    /// @return the number of elements
    [[nodiscard]] constexpr auto size() const noexcept -> usize
    {
        return m_count;
    }

    /// @return the size in bytes
    [[nodiscard]] constexpr auto size_bytes() const noexcept -> usize
    {
        return m_count * sizeof(T);
    }

    /// @return whether the view has no elements
    [[nodiscard]] constexpr auto empty() const noexcept -> bool
    {
        return m_count == 0;
    }

    /// @param index the element index
    /// @return the element
    /// @pre `index < size()`
    /// @warning Unchecked: no branch. Use `first`/`subspan` when the bound is
    /// not already proven.
    [[nodiscard]] constexpr auto operator[](usize index) const noexcept -> T&
    {
        return m_data[index];
    }

    /// @param count how many elements from the front
    /// @return a view of the first `count` elements
    /// @pre `count <= size()`
    [[nodiscard]] constexpr auto first(usize count) const noexcept -> Span
    {
        if (count > m_count)
        {
            contract_violation();
        }
        return Span(m_data, count);
    }

    /// @param offset the first element to include
    /// @param count how many elements
    /// @return a view of `count` elements starting at `offset`
    /// @pre `offset + count <= size()`
    [[nodiscard]] constexpr auto subspan(usize offset,
                                         usize count) const noexcept -> Span
    {
        if (offset > m_count || count > m_count - offset)
        {
            contract_violation();
        }
        return Span(m_data + offset, count);
    }

    /// @return an iterator to the first element, for range-`for`
    [[nodiscard]] constexpr auto begin() const noexcept -> T*
    {
        return m_data;
    }

    /// @return an iterator one past the last element, for range-`for`
    [[nodiscard]] constexpr auto end() const noexcept -> T*
    {
        return m_data + m_count;
    }

private:
    T* m_data{};
    usize m_count{};
};

/// Deduction guide, so `Span{pointer, count}` works without spelling the type.
template<typename T> Span(T*, usize) -> Span<T>;

/// Deduction guide for arrays.
template<typename T, usize N> Span(T (&)[N]) -> Span<T>;
}  // namespace dreadstd::core
