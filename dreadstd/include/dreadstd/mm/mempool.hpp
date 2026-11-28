#pragma once

/// @file mempool.hpp
/// @brief Bulk-32 handout of fixed-size objects, with a per-core cache in front of a caller-owned
/// free list.
///
/// A `Mempool<T, Backing>` moves fixed-size objects between a caller's free list and a per-core
/// cache in bulks of 32. `get` takes a bulk out of the cache and `put` hands one back; the cache is
/// refilled from the backing only when it can no longer serve a whole bulk. Nothing here allocates,
/// frees, constructs or destroys: the objects belong to the backing, the backing belongs to the
/// caller, and the pool never grows -- so there is no page operation anywhere on this path. A
/// refill is a run of free-list pops over storage the caller already owns.
///
/// **A bulk is 32 objects, and a short bulk is not an error.** `get` fills up to `k_bulk` pointers
/// into the array the caller passed and reports how many it filled: 32 when the cache, plus one
/// refill, has them, and fewer when the backing ran dry mid-bulk. A caller that needs exactly 32
/// treats `n < k_bulk` as the tail; a caller that gets nothing at all gets
/// `MempoolError::Exhausted`. Exhaustion is a value, not a trap: "out of buffers" is a state a
/// datapath survives by dropping, and a pool that crashed instead would turn backpressure into an
/// outage.
///
/// **The cache is the watermark.** With fewer than `k_bulk` objects cached, the cache cannot serve
/// a whole bulk, so `get` refills it to `k_cache_capacity` before handing anything out. The shape
/// is DPDK's: one refill in 32 bulks, and the common case -- a burst of buffers being recycled --
/// is answered entirely out of the cache with no access to the shared free list at all. `put`
/// appends to the cache -- the bulk being returned is the one the core has just finished with, so
/// it is the one that stays local -- and gives a bulk of whatever the cache already held back to
/// the backing when there is no room for it. The backing therefore sees 32-granular traffic in both
/// directions and the objects never accumulate here.
///
/// **The backing is the caller's, and this header names only its shape.** `MempoolBacking` requires
/// `try_acquire() -> T*`, which is `nullptr` when the backing is empty, and `release(T*)`. That is
/// `Pool<T, N>` exactly, so a mempool is normally the per-core cache in front of a shared-shape
/// free list, and a test can put a counting fake there instead. The mempool owns no object and
/// takes no `Span<u8>`: it has no way to construct a `T` in raw bytes, and a page source is the
/// layer below the backing, where the caller already put it.
///
/// **One mempool per core, and no lock.** The cache index is a plain `usize` and no operation here
/// is atomic, so a mempool is single-threaded by construction -- the same contract as `Pool<T, N>`
/// -- and a per-core cache needs no synchronisation precisely because the core does not share it.
/// There is no lock to configure and no atomic to pay for on the datapath.
///
/// @unc A bulk request is not atomic with a concurrent
/// `put`. `get` is a sequence of pops and `put` a sequence of pushes, and nothing here orders the
/// two against each other: two cores using one mempool -- or one core that migrated without being
/// pinned -- interleave those pops and pushes into an order nothing defines, and the same object
/// can be handed to both or lost from both. Pinning is the caller's: this header cannot see which
/// core it runs on, does not pin, check or record it, and a mempool moved between cores keeps
/// whatever the caches held. Nor is a hand-out tracked: `put` accepts any `T*`, including one from
/// another mempool, one already put, and one the caller still holds, and nothing detects any of
/// them -- the same object then goes out twice and the count of live objects silently stops being a
/// count. A pointer used after `put` is a use-after-release no mechanism here sees. The payload is
/// not reset either: `put` does not construct or destroy, so a slot keeps the previous borrower's
/// bytes until the next caller clears them, which is the trade for not running a destructor per
/// buffer. Finally, a `Backing` that hands the same object to two mempools satisfies
/// `MempoolBacking` exactly.

#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::mm
{
using dreadstd::core::Result;
using dreadstd::core::Span;
using dreadstd::core::contract_violation;
using dreadstd::core::detail::is_same_v;
using dreadstd::core::u8;
using dreadstd::core::usize;
/// Why `Mempool::get` returned nothing.
enum class MempoolError : u8
{
    Exhausted  ///< the cache is empty and the backing had nothing to refill it with
};

/// The shape a mempool's backing store must have: a free list of `T`.
///
/// `try_acquire` returns a free object or `nullptr` when there is none -- the hot path of
/// `Pool<T, N>`, which is what makes a pool a legal backing -- and `release` returns one. Both are
/// `noexcept`: exhaustion is the `nullptr`, not an exception, and there is no other failure the
/// interface could report.
///
/// @tparam B the candidate backing type
/// @tparam T the object type the backing hands out
template<typename B, typename T>
concept MempoolBacking = requires(B& backing, T* item) {
    { backing.try_acquire() } noexcept;
    { backing.release(item) } noexcept;
    requires is_same_v<decltype(backing.try_acquire()), T*>;
    requires is_same_v<decltype(backing.release(item)), void>;
};

/// Bulk-32 handout with a per-core cache in front of a caller-owned free list.
///
/// @tparam T the fixed-size object type; nothing is constructed or destroyed here
/// @tparam Backing the caller's free list, which must satisfy `MempoolBacking`
///
/// @invariant `m_count <= k_cache_capacity` whenever control returns to the caller, and the
/// objects counted are exactly those this mempool took and has not given back.
///
/// @note Non-copyable: a copy would be a second cache over one free list, handing the same objects
/// to two cores.
template<typename T, typename Backing> class Mempool final
{
    static_assert(MempoolBacking<Backing, T>,
                  "a mempool backs onto a caller-owned free list: try_acquire() -> T* and "
                  "release(T*)");

public:
    /// Objects in one bulk operation, and the watermark: below this the cache cannot serve a bulk.
    static constexpr usize k_bulk = 32;

    /// Objects the cache holds. Two bulks, so a refill answers a bulk and leaves one in reserve.
    static constexpr usize k_cache_capacity = 2 * k_bulk;

    /// Takes the cache in front of `backing`.
    ///
    /// The cache starts empty and is filled on the first `get`, so constructing a mempool costs
    /// nothing and touches no object.
    ///
    /// @param backing the free list this mempool draws from and gives back to; it must outlive the
    /// mempool
    constexpr explicit Mempool(Backing& backing) noexcept : m_backing(backing)
    {
    }

    Mempool(Mempool const&)                    = delete;
    auto operator=(Mempool const&) -> Mempool& = delete;

    /// Takes up to one bulk of objects off the cache.
    ///
    /// When the cache holds fewer than `k_bulk` objects it is first refilled from `backing` up to
    /// `k_cache_capacity`; then up to `k_bulk` pointers are written to `out`, newest first.
    ///
    /// @param out the array to fill; it must have room for `k_bulk` pointers
    /// @return how many pointers were written -- `1` to `k_bulk` -- or `MempoolError::Exhausted`
    /// when the cache was empty and the backing had nothing for it
    /// @pre `out.size() >= k_bulk`
    /// @post on success the returned objects are the caller's and the mempool holds one fewer bulk
    /// @note A short result is a tail, not a failure: a bulk that ran out of backing part-way
    /// through returns what it managed to take. Nothing here is atomic with a concurrent `put`.
    [[nodiscard]] auto get(Span<T*> out) noexcept -> Result<usize, MempoolError>
    {
        if (out.size() < k_bulk)
        {
            contract_violation();
        }
        if (m_count < k_bulk)
        {
            refill();
        }
        if (m_count == 0)
        {
            return Result<usize, MempoolError>::err(MempoolError::Exhausted);
        }
        usize const count = m_count < k_bulk ? m_count : k_bulk;
        for (usize index = 0; index < count; ++index)
        {
            out[index] = cache()[--m_count];
        }
        return Result<usize, MempoolError>::ok(count);
    }

    /// Returns up to one bulk of objects to the cache.
    ///
    /// The objects go back on the cache, not straight to the backing: they are the bulk the core
    /// has just finished with, so they are the ones that stay local. When the cache has no room
    /// for the bulk being returned, one bulk of what it already held is given to `backing` first
    /// -- so the free list sees the same 32-granular traffic a `get` produces. Returned objects
    /// are left exactly as the caller left them -- the pool does not clear a payload -- and are
    /// immediately available to the next `get`.
    ///
    /// @param in the objects to return, usually the `k_bulk` pointers a `get` handed out, or fewer
    /// for a short bulk
    /// @pre `in.size() <= k_bulk`, and every pointer in it came from this mempool and is not
    /// already free
    /// @post the objects are reachable by the next `get`; at most one bulk was given back to the
    /// backing
    /// @warning A pointer put twice, or one from another mempool, is not detected: it lands on the
    /// cache and the next `get` hands the same object out twice.
    auto put(Span<T* const> in) noexcept -> void
    {
        if (in.size() > k_bulk)
        {
            contract_violation();
        }
        if (in.size() > k_cache_capacity - m_count)
        {
            flush();
        }
        for (usize index = 0; index < in.size(); ++index)
        {
            cache()[m_count++] = in[index];
        }
    }

private:
    /// Tops the cache up from the backing, stopping early when the backing is empty.
    ///
    /// A refill is a run of free-list pops, never a page operation: the objects already exist in
    /// the backing, and this mempool has no way to ask for more of them.
    ///
    /// @post `m_count == k_cache_capacity`, or the backing reported itself empty
    auto refill() noexcept -> void
    {
        while (m_count < k_cache_capacity)
        {
            T* const item = m_backing.try_acquire();
            if (item == nullptr)
            {
                return;
            }
            cache()[m_count++] = item;
        }
    }

    /// Gives the newest bulk on the cache back to the backing.
    ///
    /// @pre `m_count >= k_bulk`; `put` reaches this only with no room for the bulk it is
    /// returning, which means the cache holds more than a bulk. One bulk of room is enough, because
    /// a bulk is at most `k_bulk` objects and the cache holds two
    /// @post `m_count` is `k_bulk` lower
    auto flush() noexcept -> void
    {
        for (usize index = 0; index < k_bulk; ++index)
        {
            m_backing.release(cache()[--m_count]);
        }
    }

    Backing& m_backing;  ///< the caller's free list; not owned

    /// @return a view over the cache, so indexing happens in `Span`
    [[nodiscard]] auto cache() noexcept -> Span<T*>
    {
        return Span<T*>(m_cache, k_cache_capacity);
    }

    /// @return a view over the cache, so indexing happens in `Span`
    [[nodiscard]] auto cache() const noexcept -> Span<T* const>
    {
        return Span<T* const>(m_cache, k_cache_capacity);
    }

    T* m_cache[k_cache_capacity]{};  ///< the per-core cache, a stack: newest on top
    usize m_count = 0;               ///< how many entries of the cache are live
};
}  // namespace dreadstd::mm
