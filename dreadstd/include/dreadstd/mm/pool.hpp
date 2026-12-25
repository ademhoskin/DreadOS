#pragma once

/// @file pool.hpp
/// @brief A fixed free list over `N` inline objects, with an optional RAII
/// owner.
///
/// `Pool<T, N>` owns `T[N]` inline and hands out pointers into it:
/// `try_acquire` is the hot path and returns `nullptr` when empty, `acquire`
/// spells the same question as a `Result`, and `release` returns a slot.
/// Nothing allocates, and the storage is the pool object itself, so capacity is
/// a compile-time constant and a lifetime the caller can see.
///
/// `Pooled<T>` releases on destruction. Take one with `Pool::adopt` and the
/// slot returns on every exit path, including an early return; `release()` on
/// the `Pooled` gives the raw pointer back instead. It is move-only, so exactly
/// one object releases a slot, and its size is two pointers.
///
/// The free list is a plain index stack with no atomics, so a `Pool` is not
/// thread-safe: two cores acquiring from one pool race on the stack. That is
/// the intended shape, since a per-core pool needs no synchronisation; sharing
/// one across cores needs an external lock or one pool per core. Acquisition
/// does not construct: `T[N]` is constructed with the pool, `acquire` returns a
/// pointer to one of those live objects, and `release` does not destroy it, so
/// a slot keeps the previous borrower's state for the caller to reset.
///
/// @unc Double release. `release(p)` on a pointer that is also wrapped in a
/// `Pooled<T>` pushes the same slot twice, and nothing detects it: the next two
/// acquisitions hand out one object. A `Pooled<T>` that outlives its pool
/// releases through a dangling pool pointer; nothing here orders the lifetimes.
/// A pointer retained after release is a use-after-release, and no mechanism
/// here sees it. `T`'s destructor never runs on release, so state carried in a
/// slot is not reset for the next borrower. And because there are no atomics,
/// concurrent access from two cores is a data race, not a rejected operation.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/detail/utility.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::mm
{
using dreadstd::core::Array;
using dreadstd::core::Result;
using dreadstd::core::Span;
using dreadstd::core::detail::exchange;
using dreadstd::core::detail::is_default_constructible_v;
using dreadstd::core::u8;
using dreadstd::core::usize;
using dreadstd::core::Unit;
/// Why `Pool::acquire` returned nothing.
enum class PoolError : u8
{
    Exhausted,  ///< every slot is in use
};

template<typename T, usize N> class Pool;

namespace detail
{
/// The part of a `Pool<T, N>` that a `Pooled<T>` needs, independent of `N`.
///
/// A `Pooled<T>` cannot name `N`, so it cannot hold a `Pool<T, N>*`; it holds a
/// pointer to this base instead. The base is a view over the derived pool's
/// storage -- it owns nothing and its pointers are set by the derived
/// constructor -- which keeps `Pooled<T>` at two words without a virtual call.
///
/// @tparam T the slot type
template<typename T> class PoolBase
{
public:
    /// Takes one free slot.
    ///
    /// @return a pointer to the slot
    /// @pre the free count is nonzero
    [[nodiscard]] auto take() noexcept -> T*
    {
        --m_free_count;
        return m_items + m_free_slots[m_free_count];
    }

    /// Returns a slot to the free list.
    ///
    /// @param item a pointer into this pool's storage, currently acquired
    /// @pre `item` came from this pool and is not already free
    auto give_back(T* item) noexcept -> Unit
    {
        m_free_slots[m_free_count] = static_cast<usize>(item - m_items);
        ++m_free_count;
        return Unit{};
    }

protected:
    PoolBase() noexcept = default;

    T* m_items{nullptr};           ///< the derived pool's inline `T[N]`
    usize* m_free_slots{nullptr};  ///< the derived pool's free-index stack
    usize m_free_count{0};         ///< how many entries the stack holds
};
}  // namespace detail

/// Unique ownership of one pool slot, released on destruction.
///
/// Construct one with `Pool::adopt`; there is no public constructor, so a
/// `Pooled<T>` cannot be built from an arbitrary pointer and cannot release
/// memory the pool does not own. Move-only: a move transfers the slot and
/// leaves the source empty.
///
/// @tparam T the slot type
template<typename T> class Pooled
{
public:
    Pooled(Pooled const&)                    = delete;
    auto operator=(Pooled const&) -> Pooled& = delete;

    /// Takes the slot from `other`, which stops owning it.
    ///
    /// @param other the owner to move from
    Pooled(Pooled&& other) noexcept
        : m_pool{other.m_pool}, m_item{exchange(other.m_item, nullptr)}
    {
        other.m_pool = nullptr;
    }

    /// Releases this owner's slot, then takes `other`'s.
    ///
    /// @param other the owner to move from
    /// @return `*this`
    auto operator=(Pooled&& other) noexcept -> Pooled&
    {
        if (this != &other)
        {
            give_back_slot();
            m_pool = exchange(other.m_pool, nullptr);
            m_item = exchange(other.m_item, nullptr);
        }
        return *this;
    }

    /// Releases the slot if it was not transferred.
    ~Pooled()
    {
        give_back_slot();
    }

    /// @return the slot, or `nullptr` after a move or an explicit `release()`
    [[nodiscard]] auto get() const noexcept -> T*
    {
        return m_item;
    }

    /// @return the slot
    /// @pre this owns a slot
    [[nodiscard]] auto operator*() const noexcept -> T&
    {
        return *m_item;
    }

    /// @return the slot
    /// @pre this owns a slot
    [[nodiscard]] auto operator->() const noexcept -> T*
    {
        return m_item;
    }

    /// @return whether this owns a slot
    [[nodiscard]] explicit operator bool() const noexcept
    {
        return m_item != nullptr;
    }

    /// Gives the slot up without returning it. The caller becomes responsible
    /// for returning it with `Pool::release`.
    ///
    /// @return the slot, or `nullptr`; this owner is empty afterwards
    [[nodiscard]] auto release() noexcept -> T*
    {
        return exchange(m_item, nullptr);
    }

private:
    template<typename U, usize M> friend class Pool;

    /// @param base the pool the slot belongs to
    /// @param item the acquired slot
    Pooled(detail::PoolBase<T>* base, T* item) noexcept
        : m_pool{base}, m_item{item}
    {
    }

    /// Returns the owned slot, if any, to its pool.
    auto give_back_slot() noexcept -> Unit
    {
        if (m_item != nullptr)
        {
            m_pool->give_back(m_item);
            m_item = nullptr;
        }
        return Unit{};
    }

    detail::PoolBase<T>* m_pool{nullptr};  ///< where the slot returns
    T* m_item{nullptr};                    ///< the owned slot, or null
};

/// A fixed free list over `N` inline objects of type `T`.
///
/// The objects are constructed once, when the pool is constructed, and live in
/// the pool; acquiring and releasing only move indices on a stack. When the
/// stack is empty `try_acquire` returns `nullptr` and `acquire` returns
/// `PoolError::Exhausted`.
///
/// @tparam T the slot type; must be default constructible
/// @tparam N the number of slots; required to be nonzero
///
/// @note Not thread-safe by construction: no atomic is used anywhere. Use one
/// pool per core rather than a lock shared between cores.
template<typename T, usize N> class Pool final : private detail::PoolBase<T>
{
public:
    static_assert(N > 0,
                  "a pool has at least one slot; an empty pool is not a pool");
    static_assert(
        is_default_constructible_v<T>,
        "the pool owns T[N] inline, so every slot is constructed with it");

    /// A pool with every slot free.
    ///
    /// @post `try_acquire()` returns the first slot
    constexpr Pool() noexcept
    {
        this->m_items      = m_storage.data();
        this->m_free_slots = m_free_stack.data();
        this->m_free_count = N;
        for (usize index{0}; index < N; ++index)
        {
            free_stack()[index] = N - 1 - index;
        }
    }

    Pool(Pool const&)                    = delete;
    auto operator=(Pool const&) -> Pool& = delete;

    /// Returns a free slot, or `nullptr` when every slot is in use.
    ///
    /// This is the hot path: one decrement, one load, one pointer add.
    ///
    /// @return a pointer to a slot, or `nullptr`
    [[nodiscard]] auto try_acquire() noexcept -> T*
    {
        if (this->m_free_count == 0)
        {
            return nullptr;
        }
        return this->take();
    }

    /// Returns a free slot, or says the pool is exhausted.
    ///
    /// @return the slot, or `PoolError::Exhausted`
    /// @note The checked spelling of `try_acquire`. The success arm is a raw
    /// pointer, not a `Pooled<T>`: `Result` stores both arms and requires a
    /// trivially copyable one, which a move-only owner with a destructor is
    /// not. Wrap the pointer with `adopt` when the slot should be released
    /// automatically.
    [[nodiscard]] auto acquire() noexcept -> Result<T*, PoolError>
    {
        T* const item{try_acquire()};
        if (item == nullptr)
        {
            return Result<T*, PoolError>::err(PoolError::Exhausted);
        }
        return Result<T*, PoolError>::ok(item);
    }

    /// Returns a slot to the free list.
    ///
    /// @param item a pointer from `try_acquire` or `acquire`, currently
    /// acquired
    /// @pre `item` came from this pool and is not already free
    /// @warning Calling this on a pointer that is also held by a `Pooled<T>`
    /// pushes the slot twice: the next two acquisitions hand out the same
    /// object. Nothing detects it. Prefer `adopt` so the release happens once.
    auto release(T* item) noexcept -> Unit
    {
        this->give_back(item);
        return Unit{};
    }

    /// Wraps an acquired pointer so its slot returns on destruction.
    ///
    /// @param item a pointer from `try_acquire` or `acquire`, currently
    /// acquired
    /// @return an owner of that slot
    /// @pre `item` came from this pool and is not already wrapped
    [[nodiscard]] auto adopt(T* item) noexcept -> Pooled<T>
    {
        return Pooled<T>{this, item};
    }

private:
    /// @return a view over the free-index stack, so indexing happens in `Span`
    [[nodiscard]] constexpr auto free_stack() noexcept -> Span<usize>
    {
        return Span<usize>{m_free_stack.data(), N};
    }

    Array<T, N> m_storage{};         ///< the slots, constructed with the pool
    Array<usize, N> m_free_stack{};  ///< the free-index stack; entries above
                                     ///< the count are stale
};
}  // namespace dreadstd::mm
