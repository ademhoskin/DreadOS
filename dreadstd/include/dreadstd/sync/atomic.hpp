#pragma once

/// @file atomic.hpp
/// @brief Atomic operations over the compiler builtins, not `<atomic>`.
///
/// The `__atomic_*` builtins are freestanding and lower to instructions, where
/// `<atomic>` is hosted and its non-lock-free cases call `libatomic`.
/// `Atomic<T>` therefore admits only always-lock-free types, and ordering must
/// be a compile-time constant to stay one instruction; the
/// `*_relaxed`…`*_acq_rel` helpers guarantee that. No locks, no allocation, no
/// calls: usable in interrupt and NMI context.
///
/// @unc Ordering *mistakes*: the type requires one, so the
/// choice is explicit, and each operation's comment names the kinds it accepts
/// — but nothing checks the kind. `load(Order::Release)` or
/// `store(v, Order::Acquire)` compiles and reaches the builtin unchanged, and
/// whether `Relaxed` is sufficient for a given protocol is the caller's proof.
/// Validating the kind would cost a branch on every operation, which is exactly
/// the cost the constant-order helpers exist to avoid. A runtime-variable order
/// is accepted and silently costs a runtime ordering check the helpers avoid.
/// And nothing here is `constexpr` — an atomic operation is not a constant
/// expression by definition, which is why no atomic state appears in the
/// compile-time tests.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::sync
{
using dreadstd::core::detail::is_trivially_copyable_v;
using dreadstd::core::u8;
using dreadstd::core::Unit;
/// The memory orderings this library exposes.
///
/// The names are the operations, not the compiler constants: `Acquire` on a
/// store is meaningless, so see each function for what it accepts.
enum class Order : u8
{
    Relaxed,  ///< no ordering, only atomicity
    Acquire,  ///< no later access moves before this load
    Release,  ///< no earlier access moves after this store
    AcqRel,   ///< both, for a read-modify-write
    SeqCst,   ///< a single total order across all such operations
};

namespace detail
{
/// Maps an ordering to the compiler's `__ATOMIC_*` constant.
[[nodiscard]] constexpr auto atomic_order(Order order) noexcept -> int
{
    switch (order)
    {
    case Order::Relaxed:
        return __ATOMIC_RELAXED;
    case Order::Acquire:
        return __ATOMIC_ACQUIRE;
    case Order::Release:
        return __ATOMIC_RELEASE;
    case Order::AcqRel:
        return __ATOMIC_ACQ_REL;
    case Order::SeqCst:
        return __ATOMIC_SEQ_CST;
    }
    return __ATOMIC_SEQ_CST;
}
}  // namespace detail

/// A type `Atomic<T>` can hold: trivially copyable, naturally aligned, and
/// always lock-free at its size.
///
/// Named so that "this type is refused" is a testable property rather than a
/// static_assert buried in the class body, and so the failure names the
/// requirement instead of pointing at an instantiation.
///
/// @tparam T the candidate type
template<typename T>
concept AtomicValue = is_trivially_copyable_v<T> &&
                      (sizeof(T) == 1 || alignof(T) >= sizeof(T)) &&
                      __atomic_always_lock_free(sizeof(T), nullptr);

/// @tparam T the value type; see `AtomicValue`
template<AtomicValue T> class Atomic
{
public:
    /// An atomic holding `T{}`.
    constexpr Atomic() noexcept : m_value{}
    {
    }

    /// @param value the initial value
    constexpr explicit Atomic(T value) noexcept : m_value{value}
    {
    }

    Atomic(Atomic const&)                    = delete;
    auto operator=(Atomic const&) -> Atomic& = delete;

    /// @param order the ordering; `Relaxed`, `Acquire` or `SeqCst`
    /// @return the current value
    [[nodiscard]] auto load(Order order) const noexcept -> T
    {
        T out{};
        __atomic_load(&m_value, &out, detail::atomic_order(order));
        return out;
    }

    /// @param value the value to write
    /// @param order the ordering; `Relaxed`, `Release` or `SeqCst`
    auto store(T value, Order order) noexcept -> Unit
    {
        __atomic_store(&m_value, &value, detail::atomic_order(order));
        return Unit{};
    }

    /// @param value the value to write
    /// @param order the ordering; any read-modify-write ordering
    /// @return the value before the exchange
    [[nodiscard]] auto exchange(T value, Order order) noexcept -> T
    {
        T out{};
        __atomic_exchange(&m_value, &value, &out, detail::atomic_order(order));
        return out;
    }

    /// @param value the increment
    /// @param order the ordering; any read-modify-write ordering
    /// @return the value before the addition
    [[nodiscard]] auto fetch_add(T value, Order order) noexcept -> T
    {
        return __atomic_fetch_add(&m_value, value, detail::atomic_order(order));
    }

    /// @param value the decrement
    /// @param order the ordering; any read-modify-write ordering
    /// @return the value before the subtraction
    [[nodiscard]] auto fetch_sub(T value, Order order) noexcept -> T
    {
        return __atomic_fetch_sub(&m_value, value, detail::atomic_order(order));
    }

    /// @param expected updated with the observed value when the exchange fails
    /// @param desired the value to write on success
    /// @param success the ordering on success; any read-modify-write ordering
    /// @param failure the ordering on failure; must not be `Release` or
    /// `AcqRel`, and must not be stronger than `success`
    /// @return whether the exchange happened
    [[nodiscard]] auto compare_exchange(T& expected, T desired, Order success,
                                        Order failure) noexcept -> bool
    {
        return __atomic_compare_exchange(&m_value, &expected, &desired, false,
                                         detail::atomic_order(success),
                                         detail::atomic_order(failure));
    }

    // --- constant-ordering helpers ------------------------------------------
    // The order is a literal, so the builtin lowers to a single instruction.
    // Prefer these on any measured path.

    /// @return the current value, with no ordering
    [[nodiscard]] auto load_relaxed() const noexcept -> T
    {
        return load(Order::Relaxed);
    }

    /// @return the current value, with acquire ordering
    [[nodiscard]] auto load_acquire() const noexcept -> T
    {
        return load(Order::Acquire);
    }

    /// @param value the value to write, with no ordering
    auto store_relaxed(T value) noexcept -> Unit
    {
        store(value, Order::Relaxed);
        return Unit{};
    }

    /// @param value the value to write, with release ordering
    auto store_release(T value) noexcept -> Unit
    {
        store(value, Order::Release);
        return Unit{};
    }

    /// @param delta the increment
    /// @return the value before the addition
    auto fetch_add_acq_rel(T delta) noexcept -> T
    {
        return fetch_add(delta, Order::AcqRel);
    }

    /// @param value the value to write
    /// @return the value before the exchange
    auto exchange_acq_rel(T value) noexcept -> T
    {
        return exchange(value, Order::AcqRel);
    }

    /// @param expected updated with the observed value when the exchange fails
    /// @param desired the value to write on success
    /// @return whether the exchange happened
    [[nodiscard]] auto compare_exchange_acq_rel(T& expected, T desired) noexcept
        -> bool
    {
        return compare_exchange(expected, desired, Order::AcqRel,
                                Order::Acquire);
    }

private:
    mutable T
        m_value;  ///< mutable so a const `load` can pass a non-const pointer
};

/// @param order the ordering of the fence
inline auto atomic_thread_fence(Order order) noexcept -> Unit
{
    __atomic_thread_fence(detail::atomic_order(order));
    return Unit{};
}

/// @param order the ordering of the compiler-only fence
inline auto atomic_signal_fence(Order order) noexcept -> Unit
{
    __atomic_signal_fence(detail::atomic_order(order));
    return Unit{};
}
}  // namespace dreadstd::sync
