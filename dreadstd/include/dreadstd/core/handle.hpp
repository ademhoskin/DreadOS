#pragma once

/// @file handle.hpp
/// @brief Unique ownership of a single resource.
///
/// A `Handle` owns exactly one resource, enforced by construction: move-only, so there is never a
/// second owner, and the destructor releases what was not transferred — exactly once on every path,
/// including an early return.
///
/// Ownership leaves through the destructor or `release()`, which returns the raw resource and
/// leaves the `Handle` empty. There is no `close()` and no typestate annotation, since an empty
/// `Handle` is one that owns nothing, and disposing early is `h = Handle{};`.
///
/// The resource is freed by the `Dispose` callable, not `delete`, because a freestanding target
/// leaves "how does a resource go away" to the caller: return a frame, drop a reference, unmask an
/// interrupt.
///
/// @unc A `T*` taken from `get()` or `release()` outlives the Handle that owned
/// it, and no mechanism here sees a later use of it: the guarantee is against
/// double release, which is structural, not against touching a released resource.
/// A `Handle` is also not atomic, so moving one between contexts is the caller's
/// synchronisation, not this type's.

#include <dreadstd/core/detail/utility.hpp>

namespace dreadstd::core
{
using dreadstd::core::detail::exchange;
using dreadstd::core::detail::swap;
/// A uniquely-owned resource.
///
/// The strong guarantee is against double release, which is structural rather
/// than analysed. It is not a guarantee against touching an empty Handle: a
/// `T*` obtained from `get()` or `release()` can outlive the Handle, and no
/// compiler mechanism here sees that.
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
    Handle(Handle&& other) noexcept : m_ptr(exchange(other.m_ptr, nullptr))
    {
    }

    /// Releases this Handle's resource, then takes `other`'s.
    ///
    /// The self-move guard is not paranoia: without it, the release would
    /// dispose the very resource being adopted.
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
        static_assert(sizeof(Handle) == sizeof(T*),
                      "a Handle is exactly its pointer: Dispose must carry no state");
        release_current();
    }

    /// Takes ownership of `p`. The caller must not touch `p` afterwards.
    ///
    /// @param p the resource to own
    /// @return a Handle owning `p`
    /// @warning Nothing checks that `p` is not already owned: `acquire(p)` on
    /// a resource another Handle holds compiles, and the result is two owners
    /// releasing the same resource. Ownership is unique by the caller's
    /// discipline at this one call; every other path is structural.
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
    /// another owner, not in a stored `T*`.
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
    friend void swap(Handle& a, Handle& b) noexcept
    {
        swap(a.m_ptr, b.m_ptr);
    }

private:
    /// Adopts an already-owned resource; reachable only through `acquire()`.
    explicit Handle(T* p) noexcept : m_ptr(p)
    {
    }

    void release_current() noexcept
    {
        // Empty first, then release. A `Dispose` that touches this Handle -- a
        // pool slot resetting the handle it was given -- would otherwise re-enter
        // here with `m_ptr` still set and recurse until the stack ends. The
        // state has to be true before the call that can observe it, which is
        // also why `release()` and the move operations clear through `exchange`.
        T* const resource = exchange(m_ptr, nullptr);
        if (resource != nullptr)
        {
            Dispose(resource);
        }
    }

    T* m_ptr = nullptr;
};
}  // namespace dreadstd::core
