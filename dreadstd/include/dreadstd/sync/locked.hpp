#pragma once

/// @file locked.hpp
/// @brief A value bundled with its spin lock, reachable only through a guard.
///
/// `Locked<T>` owns a `Spinlock` and a `T`, and the only way to reach the `T` is a `Guard` returned
/// by `lock` or `try_lock`. There is no public accessor on `Locked` itself, so a call site that
/// forgets to lock does not compile: the invariant lives in the type rather than in a comment or a
/// thread-safety annotation.
///
/// **Threading model: externally excluded, one holder at a time.** Every access to the value is
/// under the lock, and `Guard` owns the lock for its lifetime. The guard is neither copyable nor
/// movable, so there is exactly one destructor and it unlocks exactly once.
///
/// **Ordering:** the underlying `Spinlock` acquires with an acquire exchange and releases with a
/// release store, so writes through one guard are visible to the next guard. `Locked` adds no
/// ordering of its own.
///
/// **Context:** a holder must not block on the panic path, and a guard must not be moved across a
/// context that could deadlock against the holder. Neither is checked here; see `Spinlock`.
///
/// @unc Re-entrance and deadlock are not detected: locking the same `Locked`
/// twice spins forever on the inner spinlock, and two `Locked` objects taken in
/// opposite orders deadlock exactly as their raw locks would. A `Guard` stored
/// past the lifetime of its `Locked` dereferences freed storage. The value's own
/// invariants are outside the lock's reach -- a `T` that is itself shared, or a
/// reference stored in `T` that escapes the guard, is the caller's contract.
/// `try_lock` returning an empty guard is a value, not a trap, but callers who
/// do not check it get a default-constructed `T`-free guard whose dereference is
/// undefined behaviour; the type cannot make a failed try-lock evident at the
/// dereference. The thread-safety attributes mark `Locked` as a mutex and the
/// guard as scoped, which catches an accessor added later without
/// `requires_capability`, but the current guarantee against direct access is
/// the private member, not the analyzer.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/detail/utility.hpp>
#include <dreadstd/sync/spinlock.hpp>

namespace dreadstd::sync
{
using dreadstd::core::detail::is_default_constructible_v;
using dreadstd::core::detail::move;
/// A value protected by a spin lock.
///
/// Construct it with the value, or default-construct it when `T` is default
/// constructible. The value itself is private and has no accessor: `lock()` or
/// `try_lock()` returns the only key, and the key's destructor releases the
/// lock.
///
/// @tparam T the protected value type
///
/// @note Neither copyable nor movable. A copy would need a second lock or an
/// unlocked window, and a move would invalidate the address a live guard holds.
template<typename T> class [[clang::capability("mutex")]] Locked
{
public:
    /// The RAII key to a `Locked`'s value.
    ///
    /// It holds the lock from construction to destruction and exposes the value
    /// only through `operator*`, `operator->` and `get`. It is neither copyable
    /// nor movable, so there is exactly one unlock and no moved-from state that
    /// could unlock twice.
    ///
    /// @note Default construction is private: an empty guard is produced only by
    /// a failed `try_lock`, and `operator bool` is the question that
    /// distinguishes it.
    class [[clang::scoped_lockable]] Guard
    {
    public:
        /// Deleted: two guards over one lock would unlock it twice.
        Guard(Guard const&) = delete;

        /// Deleted: see the copy constructor.
        auto operator=(Guard const&) -> Guard& = delete;

        /// Deleted: a moved-from guard would still have to decide who unlocks.
        Guard(Guard&&) = delete;

        /// Deleted: see the move constructor.
        auto operator=(Guard&&) -> Guard& = delete;

        /// Releases the lock if this guard owns it.
        ///
        /// @post the lock is free when `operator bool` was true, and this guard
        /// no longer reaches the value
        ~Guard() noexcept __attribute__((release_capability()))
        {
            unlock();
        }

        /// @return whether this guard holds the lock
        [[nodiscard]] explicit operator bool() const noexcept
        {
            return m_owner != nullptr;
        }

        /// @return the protected value
        /// @pre `operator bool` is true
        /// @warning No check: dereferencing an empty guard is undefined
        /// behaviour. The guard form that always owns is `lock()`; `try_lock()`
        /// is the one whose result must be inspected.
        [[nodiscard]] auto operator*() const noexcept -> T&
        {
            return m_owner->m_value;
        }

        /// @return a pointer to the protected value
        /// @pre `operator bool` is true
        [[nodiscard]] auto operator->() const noexcept -> T*
        {
            return &m_owner->m_value;
        }

        /// @return a pointer to the protected value, or `nullptr` for an empty
        /// guard
        /// @pre the pointer must not be dereferenced when `operator bool` is
        /// false
        /// @note The named form for a call site that wants a pointer rather than
        /// the operators; it is the same borrow, with the same lifetime -- the
        /// guard, not the `Locked`.
        [[nodiscard]] auto get() const noexcept -> T*
        {
            return m_owner == nullptr ? nullptr : &m_owner->m_value;
        }

    private:
        friend class Locked;

        /// Marks the guard as owning a lock the caller has already taken.
        struct AdoptTag
        {
        };

        /// An empty guard; produced only by a failed `try_lock`.
        constexpr Guard() noexcept = default;

        /// Takes the lock and becomes the guard for `owner`.
        ///
        /// @param owner the locked value
        /// @post the inner lock is held
        explicit Guard(Locked& owner) noexcept __attribute__((acquire_capability(owner)))
            : m_owner(&owner)
        {
            m_owner->m_lock.lock();
        }

        /// Becomes the guard for an already-locked `owner`, without locking
        /// again.
        ///
        /// @param owner the locked value
        /// @pre the calling thread holds `owner.m_lock`
        /// @note The unnamed `AdoptTag` disambiguates this from the locking
        /// constructor.
        Guard(Locked& owner, AdoptTag) noexcept __attribute__((acquire_capability(owner)))
            : m_owner(&owner)
        {
        }

        /// Releases the lock exactly once.
        auto unlock() noexcept -> void
        {
            if (m_owner != nullptr)
            {
                m_owner->m_lock.unlock();
                m_owner = nullptr;
            }
        }

        Locked* m_owner = nullptr;  ///< the owner while held, `nullptr` when empty
    };

    /// A `Locked` holding a default-constructed `T`.
    ///
    /// @pre `T` is default constructible
    /// @post the value is `T{}` and the lock is free
    constexpr Locked() noexcept
        requires is_default_constructible_v<T>
        : m_lock{}, m_value{}
    {
    }

    /// A `Locked` holding `value`.
    ///
    /// @param value the initial value, moved in
    /// @post the value equals the argument and the lock is free
    explicit constexpr Locked(T value) noexcept : m_lock{}, m_value(move(value))
    {
    }

    /// Deleted: a copy would need a second lock or an unlocked copy window.
    Locked(Locked const&) = delete;

    /// Deleted: see the copy constructor.
    auto operator=(Locked const&) -> Locked& = delete;

    /// Deleted: a move invalidates the address a live guard holds.
    Locked(Locked&&) = delete;

    /// Deleted: see the move constructor.
    auto operator=(Locked&&) -> Locked& = delete;

    /// Spins until the lock is taken and returns the key to the value.
    ///
    /// @return a guard that holds the lock
    /// @pre the calling thread does not already hold this lock
    /// @note Never on a panic path: this waits, and a panic path may not.
    [[nodiscard]] auto __attribute__((acquire_capability())) lock() noexcept -> Guard
    {
        return Guard{*this};
    }

    /// Attempts the lock without waiting.
    ///
    /// @return a guard that holds the lock, or an empty guard when another
    /// thread held it; `operator bool` is the question
    /// @note The non-blocking form, for a panic path or a caller that has other
    /// work to do. The empty result is a value, not a trap.
    [[nodiscard]] auto __attribute__((try_acquire_capability(true))) try_lock() noexcept -> Guard
    {
        if (!m_lock.try_lock())
        {
            return Guard{};
        }
        return Guard{*this, typename Guard::AdoptTag{}};
    }

private:
    Spinlock m_lock;  ///< the only lock over `m_value`
    T m_value;        ///< reachable only through a `Guard`
};
}  // namespace dreadstd::sync
