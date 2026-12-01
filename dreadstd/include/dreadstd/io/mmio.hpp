#pragma once

/// @file mmio.hpp
/// @brief Volatile access to memory-mapped device registers.
///
/// A device register is memory the CPU loads and stores, but the compiler must
/// not cache, merge, split or delete those accesses: a read may clear an
/// interrupt, a write may ring a doorbell, two accesses may be two events.
/// `Mmio<T>` is that address with the access width attached, and its only
/// operations are `load` and `store`.
///
/// One access per call: `load` is one volatile read and `store` one volatile
/// write, `T` being 8, 16, 32 or 64 bits so a struct can never be copied whole;
/// `check-mmio-codegen` asserts each body is one register access and no
/// libatomic call. Ordering is explicit at every call, with no default and no
/// implicit `SeqCst`, as in `Atomic<T>`: the access is volatile and the fence
/// goes after a load or before a store. A run-time `Order` costs a dispatch
/// inside the fence builtin, so pass a constant on any measured path.
///
/// @unc The address: nothing checks that the pointer is
/// non-null, in a mapped device region, or aligned to `alignof(T)`. Those are
/// properties of the mapping the driver installed, and a check on every access
/// is exactly the cost this type exists to avoid. Nothing checks that `T`'s
/// width matches the register's: a 32-bit register read as `u64` is two
/// accesses the device did not agree to. Ordering mistakes are not diagnosed
/// either -- `load(Order::Release)` compiles and does what a release fence
/// after a read does, which is not what the caller probably meant. And the
/// fence is a CPU ordering operation, not a device flush: posted writes that
/// must be visible before a doorbell need the read-back or maintenance
/// operation the device requires, which this header does not provide.
///
/// Copying an `Mmio<T>` copies the address, not the register. There is no
/// conversion to `T` and no `operator=(T)`, so `store` is the only way to write
/// the register.

#include <dreadstd/core/byte_cast.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/sync/atomic.hpp>

namespace dreadstd::io
{
using dreadstd::core::Integer;
using dreadstd::core::from_address;
using dreadstd::core::usize;
using dreadstd::core::Unit;
using dreadstd::sync::Order;
using dreadstd::sync::atomic_thread_fence;
/// A scalar type `Mmio<T>` can access in one operation.
///
/// The widths are the ones a device register has. `Integer` already refuses
/// `bool` and the character types; the size test refuses a struct or an array,
/// which a single store would have to copy through a temporary -- the struct
/// copy this type exists to prevent.
///
/// @tparam T the candidate type
template<typename T>
concept MmioValue =
    Integer<T> &&
    (sizeof(T) == 1 || sizeof(T) == 2 || sizeof(T) == 4 || sizeof(T) == 8);

/// A memory-mapped register at a fixed address.
///
/// @tparam T the access width; see `MmioValue`
///
/// @note The wrapper is one pointer, so it adds no storage and no alignment of
/// its own. It is trivially copyable; a copy is another handle to the same
/// register, not an access.
template<MmioValue T> class Mmio
{
public:
    /// Wraps an already-mapped register address.
    ///
    /// @param address the register; must be non-null and aligned to
    /// `alignof(T)`
    /// @pre `address` is a valid mapping for one `T` access
    /// @note The precondition is not checked. See the `@file` block for why.
    explicit constexpr Mmio(T* address) noexcept : m_address{address}
    {
    }

    /// Builds a handle from an integer address.
    ///
    /// @param address the register address as an integer
    /// @return a handle for that address
    /// @pre `address` is a valid mapping for one `T` access, aligned to
    /// `alignof(T)`
    /// @note Not `constexpr`: an integer-to-pointer conversion is not a
    /// constant expression. A driver reaches this once, from the address its
    /// mapping step returned.
    [[nodiscard]] static auto from_address(usize address) noexcept -> Mmio
    {
        return Mmio{dreadstd::core::from_address<T>(address)};
    }

    /// Reads the register once.
    ///
    /// @param order the fencing; `Relaxed`, `Acquire` or `SeqCst`
    /// @return the value the register held
    /// @note The fence is after the read, which is the position an acquire
    /// fence needs. A `Release` or `AcqRel` argument is accepted and orders as
    /// the corresponding fence does; it is not the useful choice for a load.
    [[nodiscard]] auto load(Order order) const noexcept -> T
    {
        T const value{*m_address};
        atomic_thread_fence(order);
        return value;
    }

    /// Writes the register once.
    ///
    /// @param value the value to write
    /// @param order the fencing; `Relaxed`, `Release` or `SeqCst`
    /// @note The fence is before the write, which is the position a release
    /// fence needs. An `Acquire` or `AcqRel` argument is accepted and orders as
    /// the corresponding fence does; it is not the useful choice for a store.
    auto store(T value, Order order) noexcept -> Unit
    {
        atomic_thread_fence(order);
        *m_address = value;
        return Unit{};
    }

private:
    T volatile* m_address;  ///< the register; the mapping asserts it is valid
};
}  // namespace dreadstd::io
