#pragma once

/// @file stat_vector.hpp
/// @brief A fixed-capacity vector: `N` slots, a runtime length.
///
/// `StatVector<T, N>` is a `T[N]` and one `usize` length: it never allocates,
/// throws or grows, and `push` returns a `Result` when full, so "full" is a
/// value to look at rather than a sentinel or a dropped element.
///
/// **Why `T` is constrained:** trivially copyable and trivially destructible
/// keep the type trivially copyable and constinit-able, make live-only
/// iteration `[0, size())`, and reduce `pop_back`/`clear` to length
/// adjustments. A type that owns a resource is stored as a pointer or a
/// `Handle`, released where its owner is defined. The two traits overlap
/// (trivial copyability implies a trivial destructor), but the destructor is
/// named because live-only iteration rests on it.
///
/// **Default construction value-initializes the storage:** `T m_storage[N]{}`
/// is what makes the constructor a constant expression, and so a
/// namespace-scope `constinit StatVector` legal; the cost is `N` stores once,
/// and element access adds nothing.
///
/// **Bounds:** `operator[]` is unchecked, like `Span`; `pop_back` on empty
/// traps through `contract_violation`, since `m_length - 1` would wrap to a
/// huge live length. **Threading:** no atomics, no locks, a value its owning
/// thread mutates in place, usable from IRQ context while the sharing rule
/// holds.
///
/// @unc A wrong index: `operator[]` has no check, so `index >= size()` is
/// undefined behaviour, and an index below `capacity()` reads a stale element
/// left by `clear` or `pop_back` instead of trapping. A dropped `push` result:
/// `[[nodiscard]]` rejects the discard of the `Result`, but nothing recovers
/// the element that was not stored. Aliasing through `data()`: the pointer does
/// not extend this object's lifetime, and a later `push` that reuses a slot
/// leaves the pointer reading a stale value, which no check here detects. A
/// data race: one core mutating while another reads is undefined and the type
/// carries no atomic to report it.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
using dreadstd::core::detail::is_trivially_copyable_v;
/// Why `StatVector::push` failed.
enum class VectorError : u8
{
    Full,  ///< the vector is at capacity; the element was not stored
};

/// A fixed-capacity vector whose length is a runtime value.
///
/// @tparam T the element type; trivially copyable and trivially destructible
/// @tparam N the capacity in elements; at least 1
///
/// @invariant `m_length <= N`, and `[0, m_length)` names the live elements.
/// Everything in
/// `[m_length, N)` is storage that holds a stale or value-initialized element
/// and must not be read.
template<typename T, usize N>
    requires (is_trivially_copyable_v<T> && __is_trivially_destructible(T))
class StatVector
{
    static_assert(N > 0, "a zero-capacity vector has no legal index and no "
                         "push that can succeed");

public:
    /// An empty vector.
    ///
    /// @post `empty()` is true and every slot is value-initialized
    /// @note `constexpr` rather than `= default`: with the member initializers
    /// below it makes the default constructor a constant expression, so
    /// `constinit StatVector<T, N>` needs no initializer function.
    constexpr StatVector() noexcept = default;

    /// @return the storage, as the first element's address; never null
    /// @note The pointer does not extend this object's lifetime, and `push`
    /// writes through it: an element at an index below `size()` is overwritten
    /// once it is popped and pushed again.
    [[nodiscard]] constexpr auto data() noexcept -> T*
    {
        return m_storage.data();
    }

    /// @return the storage, as the first element's address; never null
    [[nodiscard]] constexpr auto data() const noexcept -> T const*
    {
        return m_storage.data();
    }

    /// @return the number of live elements
    [[nodiscard]] constexpr auto size() const noexcept -> usize
    {
        return m_length;
    }

    /// @return `N`, the number of elements the object can hold
    [[nodiscard]] constexpr auto capacity() const noexcept -> usize
    {
        return N;
    }

    /// @return whether no element is live
    [[nodiscard]] constexpr auto empty() const noexcept -> bool
    {
        return m_length == 0;
    }

    /// @return whether `push` would fail with `VectorError::Full`
    [[nodiscard]] constexpr auto full() const noexcept -> bool
    {
        return m_length == N;
    }

    /// Unchecked element access.
    ///
    /// @param index the element index
    /// @return the element at `index`
    /// @pre `index < size()`
    /// @warning No check and no branch: an index at or past `size()` is
    /// undefined behaviour, and one below `capacity()` reads a stale element
    /// instead of trapping.
    [[nodiscard]] constexpr auto operator[](usize index) noexcept -> T&
    {
        return storage()[index];
    }

    /// @param index the element index
    /// @return the element at `index`, read-only
    /// @pre `index < size()`
    /// @warning Unchecked, as the mutable overload is.
    [[nodiscard]] constexpr auto operator[](usize index) const noexcept
        -> T const&
    {
        return storage()[index];
    }

    /// @return an iterator to the first live element, for range-`for`
    [[nodiscard]] constexpr auto begin() noexcept -> T*
    {
        return m_storage.data();
    }

    /// @return an iterator one past the last live element, for range-`for`
    [[nodiscard]] constexpr auto end() noexcept -> T*
    {
        return storage().first(m_length).end();
    }

    /// @return an iterator to the first live element, for range-`for`
    [[nodiscard]] constexpr auto begin() const noexcept -> T const*
    {
        return m_storage.data();
    }

    /// @return an iterator one past the last live element, for range-`for`
    [[nodiscard]] constexpr auto end() const noexcept -> T const*
    {
        return storage().first(m_length).end();
    }

    /// Appends a copy of `value`.
    ///
    /// @param value the element to append
    /// @return `Unit` on success, `VectorError::Full` when the vector is
    /// already at capacity
    /// @post `size()` grows by one on success and is unchanged on failure
    /// @note The result is `[[nodiscard]]`: a dropped `Full` is an element that
    /// vanished with no trace.
    [[nodiscard]] constexpr auto push(T value) noexcept
        -> Result<Unit, VectorError>
    {
        if (full())
        {
            return Result<Unit, VectorError>::err(VectorError::Full);
        }
        storage()[m_length] = value;
        ++m_length;
        return Result<Unit, VectorError>::ok(Unit{});
    }

    /// Removes the last live element and returns it.
    ///
    /// @return the element that was last
    /// @pre `!empty()`
    /// @post `size()` shrinks by one
    /// @note The precondition is enforced: an empty pop traps through
    /// `contract_violation`, because the unsigned `m_length - 1` would wrap to
    /// a length past capacity. The slot keeps its old value underneath
    /// `size()`; nothing else is written.
    [[nodiscard]] constexpr auto pop_back() noexcept -> T
    {
        if (empty())
        {
            contract_violation();
        }
        --m_length;
        return storage()[m_length];
    }

    /// Drops every live element.
    ///
    /// @post `empty()` is true
    /// @note A length store, not a loop: `T` has no destructor, and the values
    /// stay in the storage, so a read through `data()` past `size()` sees them.
    constexpr auto clear() noexcept -> Unit
    {
        m_length = 0;
        return Unit{};
    }

private:
    /// @return a view over the capacity, so indexing happens in `Span`
    [[nodiscard]] constexpr auto storage() noexcept -> Span<T>
    {
        return Span<T>{m_storage.data(), N};
    }

    /// @return a view over the capacity, so indexing happens in `Span`
    [[nodiscard]] constexpr auto storage() const noexcept -> Span<T const>
    {
        return Span<T const>{m_storage.data(), N};
    }

    Array<T, N> m_storage{};  ///< capacity slots; only `[0, m_length)` are live
    usize m_length{};  ///< invariant: `<= N`, the number of live elements
};
}  // namespace dreadstd::core
