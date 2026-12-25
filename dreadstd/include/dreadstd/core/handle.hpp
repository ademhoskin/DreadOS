#pragma once

/// @file handle.hpp
/// @brief Unique ownership of a single resource.
///
/// A move-only owner: there is never a second owner, and the destructor
/// releases what was not transferred, exactly once on every path, including an
/// early return. Ownership leaves through the destructor or `release()`, which
/// returns the raw resource and leaves the Handle empty. There is no `close()`;
/// an empty `Handle` owns nothing, so dispose early with `h = Handle{};`. The
/// `Dispose` callable, not `delete`, frees the resource, because a freestanding
/// target leaves "how does a resource go away" to the caller: return a frame,
/// drop a reference, unmask an interrupt.
///
/// @unc A `T*` from `get()` or `release()` outlives the Handle that owned it,
/// and nothing here sees a later use: the guarantee is against double release,
/// which is structural, not against touching a released resource. A `Handle` is
/// not atomic, so moving one between contexts is the caller's synchronisation,
/// not this type's.

#include <dreadstd/core/detail/utility.hpp>
#include <dreadstd/core/unit.hpp>

namespace dreadstd::core
{
using dreadstd::core::detail::exchange;
using dreadstd::core::detail::swap;
/// A uniquely-owned resource.
///
/// The strong guarantee is against double release, which is structural rather
/// than analysed. It is not a guarantee against touching an empty Handle: a
/// `T*` from `get()` or `release()` can outlive it.
///
/// @tparam T the owned resource type
/// @tparam Dispose a callable `void(T*) noexcept` that releases a `T*`
template<typename T, auto Dispose>
    requires requires(T* p) {
        { Dispose(p) } noexcept;
    }
class Handle
{
public:
    /// An empty Handle: owns nothing, destroys cleanly.
    Handle() noexcept = default;

    Handle(Handle const&)                    = delete;
    auto operator=(Handle const&) -> Handle& = delete;

    /// Takes ownership from `other`, which is left empty.
    ///
    /// @param other the Handle to take ownership from
    Handle(Handle&& other) noexcept : m_ptr{exchange(other.m_ptr, nullptr)}
    {
    }

    /// Releases this Handle's resource, then takes `other`'s.
    ///
    /// The self-move guard is load-bearing: without it, the release would
    /// dispose the resource being adopted.
    ///
    /// @param other the Handle to take ownership from
    /// @return `*this`
    auto operator=(Handle&& other) noexcept -> Handle&
    {
        if (this != &other)
        {
            release_current();
            m_ptr = exchange(other.m_ptr, nullptr);
        }
        return *this;
    }

    /// Releases the resource if it was not transferred.
    ~Handle()
    {
        static_assert(
            sizeof(Handle) == sizeof(T*),
            "a Handle is exactly its pointer: Dispose must carry no state");
        release_current();
    }

    /// Takes ownership of `p`. The caller must not touch `p` afterwards.
    ///
    /// @param p the resource to own
    /// @return a Handle owning `p`
    /// @warning Nothing checks that `p` is not already owned: `acquire(p)` on a
    /// resource another Handle holds compiles, and the result is two owners
    /// releasing the same resource. Uniqueness rests on the caller's discipline
    /// at this one call; every other path is structural.
    [[nodiscard]] static auto acquire(T* p) noexcept -> Handle
    {
        return Handle(p);
    }

    /// Gives up ownership without releasing it. The caller becomes responsible.
    ///
    /// @return the owned resource, or `nullptr`; the Handle owns nothing after
    [[nodiscard]] auto release() noexcept -> T*
    {
        return exchange(m_ptr, nullptr);
    }

    /// The owned resource, or `nullptr` for an empty Handle.
    ///
    /// Non-owning: the pointer is valid only while this Handle owns it and must
    /// not outlive it. A borrow that outlives the call belongs in a `span` or
    /// another owner, not a stored `T*`.
    ///
    /// @return the owned resource, or `nullptr`
    [[nodiscard]] auto get() const noexcept -> T*
    {
        return m_ptr;
    }

    /// @return the owned resource
    [[nodiscard]] auto operator*() const noexcept -> T&
    {
        return *m_ptr;
    }

    /// @return the owned resource
    [[nodiscard]] auto operator->() const noexcept -> T*
    {
        return m_ptr;
    }

    /// @return whether this Handle owns a resource
    explicit operator bool() const noexcept
    {
        return m_ptr != nullptr;
    }

    /// Exchanges the owned resources; neither is released.
    friend auto swap(Handle& a, Handle& b) noexcept -> Unit
    {
        swap(a.m_ptr, b.m_ptr);
        return Unit{};
    }

private:
    /// Adopts an already-owned resource; reachable only through `acquire()`.
    explicit Handle(T* p) noexcept : m_ptr{p}
    {
    }

    auto release_current() noexcept -> Unit
    {
        // Clear first: a `Dispose` that touches this Handle (a pool slot
        // resetting its argument) would otherwise re-enter with `m_ptr` still
        // set and recurse. `release` and the moves clear through `exchange` for
        // the same reason.
        T* const resource{exchange(m_ptr, nullptr)};
        if (resource != nullptr)
        {
            Dispose(resource);
        }
        return Unit{};
    }

    T* m_ptr{nullptr};
};
}  // namespace dreadstd::core
