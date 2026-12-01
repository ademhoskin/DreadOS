// Tests for dreadstd::mm::mempool -- bulk-32 handout with a per-core cache.
//
// Written from the header's contract: 32 objects per bulk, a short bulk rather
// than a trap when the backing runs dry, exhaustion as a `Result`, put/reget
// conservation, and no page operation anywhere on the path. The backing here is
// a fake that counts every call a mempool makes to it, so "the hot path never
// touches the free list" and "nothing asks for a page" are numbers, not claims.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/mm/mempool.hpp>
#include <dreadstd/mm/pool.hpp>

#include <type_traits>

#include "death.hpp"
#include <doctest/doctest.h>

using dreadstd::mm::MempoolError;
using dreadstd::mm::Pool;
using dreadstd::core::Span;
using dreadstd::core::u32;
using dreadstd::core::usize;

namespace
{
using dreadstd::core::Array;
using dreadstd::mm::Mempool;
using dreadstd::core::Result;
using dreadstd::core::Unit;

/// A payload whose value proves the test is looking at the object it acquired.
struct Slot
{
    u32 value;
};

/// A free list that records what a mempool asks of it.
///
/// `refill_from_pages` is the only way this fake grows, and the only member
/// that raises the page counter. `MempoolBacking` names two functions and
/// neither of them allocates, so a page count that does not move across a run
/// of gets and puts is the evidence that the datapath asked for no page.
class FakeBacking
{
public:
    /// The most objects this fake can hand out.
    static constexpr usize CAPACITY{128};

    /// Registers `count` free objects, standing in for the page the kernel
    /// handed over before the datapath started.
    ///
    /// @param count how many objects to make free; at most `CAPACITY`
    auto refill_from_pages(usize count) noexcept -> void
    {
        ++m_page_operations;
        m_free_count = count;
        for (usize index{0}; index < count; ++index)
        {
            m_free[index] = &m_slots[count - 1 - index];
        }
    }

    /// @return a free object, or `nullptr` when every one of them is out
    auto try_acquire() noexcept -> Slot*
    {
        ++m_take_calls;
        if (m_free_count == 0)
        {
            return nullptr;
        }
        return m_free[--m_free_count];
    }

    /// @param item an object to make free again
    auto release(Slot* item) noexcept -> Unit
    {
        ++m_give_calls;
        m_free[m_free_count++] = item;
        return Unit{};
    }

    /// @return how many objects the mempool took from this backing
    [[nodiscard]] auto take_calls() const noexcept -> usize
    {
        return m_take_calls;
    }

    /// @return how many objects the mempool gave back to this backing
    [[nodiscard]] auto give_calls() const noexcept -> usize
    {
        return m_give_calls;
    }

    /// @return how many times this fake was asked for a page
    [[nodiscard]] auto page_operations() const noexcept -> usize
    {
        return m_page_operations;
    }

    /// @param item a pointer to test
    /// @return whether `item` points into this backing's storage
    [[nodiscard]] auto owns(Slot const* item) const noexcept -> bool
    {
        return item >= m_slots.data() && item < m_slots.data() + CAPACITY;
    }

private:
    Array<Slot, CAPACITY>
        m_slots{};               ///< the objects a page would have provided
    Slot* m_free[CAPACITY]{};    ///< the free list, as a stack of pointers
    usize m_free_count{0};       ///< how many entries of the free list are live
    usize m_take_calls{0};       ///< `try_acquire` calls, from the mempool
    usize m_give_calls{0};       ///< `release` calls, from the mempool
    usize m_page_operations{0};  ///< raised only by `refill_from_pages`
};

/// The mempool under test, over the counting fake.
using Cache = Mempool<Slot, FakeBacking>;

/// The mempool under test over the shipped free list: what a caller without a
/// counting fake backs onto.
using PooledCache = Mempool<Slot, Pool<Slot, 64>>;

/// One bulk request: the pointers `get` wrote, and how many it reported.
struct Bulk
{
    Slot* items[Cache::k_bulk]{};  ///< the pointers written; `count` of them
                                   ///< are live
    usize count{0};  ///< what `get` reported, or 0 when it reported nothing

    /// @return the whole array, the span `get` must be given
    [[nodiscard]] auto storage() -> Span<Slot*>
    {
        return Span<Slot*>(items, Cache::k_bulk);
    }

    /// @return the live pointers, the span `put` accepts
    [[nodiscard]] auto live() const -> Span<Slot* const>
    {
        return Span<Slot* const>(items, count);
    }
};

/// Requests one bulk from `cache`, recording what it handed over.
///
/// @param cache the mempool to take from
/// @param bulk the destination; `count` is set on success
/// @return the mempool's own answer, so an exhaustion case can inspect it
auto take(Cache& cache, Bulk& bulk) -> Result<usize, MempoolError>
{
    auto const result{cache.get(bulk.storage())};
    if (result.has_value())
    {
        bulk.count = result.value();
    }
    return result;
}

/// @param bulk pointers to test
/// @return whether every live pointer is distinct
auto all_distinct(Bulk const& bulk) -> bool
{
    for (usize i{0}; i < bulk.count; ++i)
    {
        for (usize j{i + 1}; j < bulk.count; ++j)
        {
            if (bulk.items[i] == bulk.items[j])
            {
                return false;
            }
        }
    }
    return true;
}

/// @param a one bulk
/// @param b another
/// @return whether no object appears in both
auto are_disjoint(Bulk const& a, Bulk const& b) -> bool
{
    for (usize i{0}; i < a.count; ++i)
    {
        for (usize j{0}; j < b.count; ++j)
        {
            if (a.items[i] == b.items[j])
            {
                return false;
            }
        }
    }
    return true;
}

/// @param a one bulk
/// @param b another
/// @return whether the two bulks hold the same set of objects, in any order
auto same_objects(Bulk const& a, Bulk const& b) -> bool
{
    if (a.count != b.count)
    {
        return false;
    }
    for (usize i{0}; i < a.count; ++i)
    {
        bool found{false};
        for (usize j{0}; j < b.count; ++j)
        {
            found = found || a.items[i] == b.items[j];
        }
        if (!found)
        {
            return false;
        }
    }
    return true;
}

/// @param bulk pointers to test
/// @param backing where they are supposed to come from
/// @return whether every live pointer is non-null and inside `backing`
auto all_backed(Bulk const& bulk, FakeBacking const& backing) -> bool
{
    for (usize index{0}; index < bulk.count; ++index)
    {
        if (bulk.items[index] == nullptr || !backing.owns(bulk.items[index]))
        {
            return false;
        }
    }
    return true;
}

/// @param bulk pointers to test
/// @return whether every live pointer is non-null
auto all_non_null(Bulk const& bulk) -> bool
{
    for (usize index{0}; index < bulk.count; ++index)
    {
        if (bulk.items[index] == nullptr)
        {
            return false;
        }
    }
    return true;
}
}  // namespace

// ---------------------------------------------------------------------------
// Shape
// ---------------------------------------------------------------------------

// The bulk size and the cache depth are the contract, not tuning knobs.
static_assert(Cache::k_bulk == 32, "a bulk op moves 32 objects");
static_assert(Cache::k_cache_capacity == 64, "the cache holds two bulks");

// The cache is inline storage: the backing reference, the pointers, and the
// count. Nothing is allocated and nothing the object holds is unaccounted for.
static_assert(sizeof(Cache) == sizeof(FakeBacking*) +
                                   Cache::k_cache_capacity * sizeof(Slot*) +
                                   sizeof(usize),
              "a mempool is a backing reference plus an inline cache");

// A copy would be a second cache over one free list, handing one object twice.
static_assert(!std::is_copy_constructible_v<Cache>,
              "a mempool cannot be copied");
static_assert(!std::is_copy_assignable_v<Cache>,
              "a mempool cannot be assigned");

// ---------------------------------------------------------------------------
// Exactly 32 per bulk op
// ---------------------------------------------------------------------------

TEST_CASE("one bulk op hands out exactly 32 objects")
{
    FakeBacking backing;
    backing.refill_from_pages(64);
    Cache cache{backing};

    Bulk bulk;
    auto const result{take(cache, bulk)};

    REQUIRE(result.has_value());
    CHECK(bulk.count == Cache::k_bulk);
    CHECK(all_backed(bulk, backing));
    CHECK(all_distinct(bulk));
}

TEST_CASE("a bulk never hands out more than 32, however full the cache is")
{
    FakeBacking backing;
    backing.refill_from_pages(FakeBacking::CAPACITY);
    Cache cache{backing};

    // The first get refills the cache to its whole capacity, so the second one
    // is served from a cache that holds more than one bulk.
    Bulk first;
    Bulk second;
    REQUIRE(take(cache, first).has_value());
    REQUIRE(take(cache, second).has_value());

    CHECK(first.count == Cache::k_bulk);
    CHECK(second.count == Cache::k_bulk);
    CHECK(are_disjoint(first, second));
    CHECK(all_backed(first, backing));
    CHECK(all_backed(second, backing));
}

// ---------------------------------------------------------------------------
// The watermark
// ---------------------------------------------------------------------------

TEST_CASE("the second bulk comes out of the cache without touching the backing")
{
    FakeBacking backing;
    backing.refill_from_pages(64);
    Cache cache{backing};

    Bulk first;
    REQUIRE(take(cache, first).has_value());
    // One refill, to the whole cache: 64 pops, and not one more.
    CHECK(backing.take_calls() == Cache::k_cache_capacity);

    Bulk second;
    REQUIRE(take(cache, second).has_value());
    CHECK(second.count == Cache::k_bulk);
    // A bulk was still cached, so the watermark was not crossed and the free
    // list was not touched: this is the hot path.
    CHECK(backing.take_calls() == Cache::k_cache_capacity);
}

TEST_CASE("a bulk that runs the backing dry is short, not an error")
{
    FakeBacking backing;
    backing.refill_from_pages(40);
    Cache cache{backing};

    Bulk first;
    REQUIRE(take(cache, first).has_value());
    CHECK(first.count == Cache::k_bulk);

    // 8 objects were left after the refill, which is below the watermark, so
    // the get asks the backing for more, finds nothing, and serves 8.
    Bulk second;
    REQUIRE(take(cache, second).has_value());
    CHECK(second.count == 8);
    CHECK(all_backed(second, backing));
    CHECK(are_disjoint(first, second));

    Bulk third;
    auto const result{take(cache, third)};
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error() == MempoolError::Exhausted);
}

// ---------------------------------------------------------------------------
// Exhaustion is a value
// ---------------------------------------------------------------------------

TEST_CASE("an exhausted mempool reports Exhausted instead of trapping")
{
    FakeBacking backing;  // the page was handed out and every object with it
    Cache cache{backing};

    Bulk bulk;
    auto const first{take(cache, bulk)};
    REQUIRE_FALSE(first.has_value());
    CHECK(first.error() == MempoolError::Exhausted);
    CHECK(bulk.count == 0);

    // Repeatable: a failed bulk leaves the mempool exactly as it found it.
    auto const second{take(cache, bulk)};
    REQUIRE_FALSE(second.has_value());
    CHECK(second.error() == MempoolError::Exhausted);
}

TEST_CASE("putting a bulk back revives an exhausted mempool")
{
    FakeBacking backing;
    backing.refill_from_pages(32);
    Cache cache{backing};

    Bulk out;
    REQUIRE(take(cache, out).has_value());
    REQUIRE(out.count == Cache::k_bulk);

    Bulk probe;
    REQUIRE_FALSE(take(cache, probe).has_value());

    cache.put(out.live());

    Bulk back;
    REQUIRE(take(cache, back).has_value());
    CHECK(back.count == Cache::k_bulk);
    CHECK(all_backed(back, backing));
    CHECK(same_objects(back, out));
}

// ---------------------------------------------------------------------------
// put: the objects come back usable
// ---------------------------------------------------------------------------

TEST_CASE("objects put back are the objects the next get hands out")
{
    FakeBacking backing;
    backing.refill_from_pages(32);
    Cache cache{backing};

    Bulk out;
    REQUIRE(take(cache, out).has_value());
    REQUIRE(out.count == Cache::k_bulk);
    for (usize index{0}; index < out.count; ++index)
    {
        out.items[index]->value = static_cast<u32>(index) + 1u;
    }

    cache.put(out.live());

    Bulk again;
    REQUIRE(take(cache, again).has_value());
    REQUIRE(again.count == Cache::k_bulk);
    CHECK(same_objects(again, out));

    // The payload is the caller's: the mempool neither constructs nor clears a
    // slot, so the previous borrower's value is still there. What matters is
    // that every object is writable the moment it comes back.
    for (usize index{0}; index < again.count; ++index)
    {
        CHECK(again.items[index]->value != 0);
        again.items[index]->value = 99;
        CHECK(again.items[index]->value == 99);
    }
}

TEST_CASE("a short bulk can be put back, and the objects are conserved")
{
    FakeBacking backing;
    backing.refill_from_pages(40);
    Cache cache{backing};

    Bulk first;
    Bulk second;
    REQUIRE(take(cache, first).has_value());
    REQUIRE(take(cache, second).has_value());
    REQUIRE(first.count == Cache::k_bulk);
    REQUIRE(second.count == 8);

    cache.put(second.live());
    cache.put(first.live());

    // All 40 are back: none duplicated, none lost.
    Bulk third;
    Bulk tail;
    REQUIRE(take(cache, third).has_value());
    REQUIRE(take(cache, tail).has_value());
    CHECK(third.count == Cache::k_bulk);
    CHECK(tail.count == 8);
    CHECK(are_disjoint(third, tail));
    CHECK(all_backed(third, backing));
    CHECK(all_backed(tail, backing));

    Bulk exhausted;
    REQUIRE_FALSE(take(cache, exhausted).has_value());
    // The whole set went out and came back without passing through the
    // backing: nothing was given back to it.
    CHECK(backing.give_calls() == 0);
}

TEST_CASE("returning more objects than the cache holds gives a bulk back to "
          "the backing")
{
    FakeBacking backing;
    backing.refill_from_pages(128);
    Cache cache{backing};

    Bulk first;
    Bulk second;
    Bulk third;
    REQUIRE(take(cache, first).has_value());
    REQUIRE(take(cache, second).has_value());
    REQUIRE(take(cache, third).has_value());
    // Two refills of a whole cache served the three bulks.
    REQUIRE(backing.take_calls() == 2 * Cache::k_cache_capacity);

    // The first bulk fits in what is left of the cache, so nothing goes back.
    cache.put(first.live());
    CHECK(backing.give_calls() == 0);

    // The second does not: one bulk of what the cache already held goes back,
    // and the objects being returned stay local.
    cache.put(second.live());
    CHECK(backing.give_calls() == Cache::k_bulk);

    cache.put(third.live());
    CHECK(backing.give_calls() == 2 * Cache::k_bulk);

    // What is left in the cache still serves a bulk with no refill.
    Bulk again;
    REQUIRE(take(cache, again).has_value());
    CHECK(again.count == Cache::k_bulk);
    CHECK(backing.take_calls() == 2 * Cache::k_cache_capacity);
}

// ---------------------------------------------------------------------------
// No allocation path
// ---------------------------------------------------------------------------

TEST_CASE("a recycling datapath performs no page operation")
{
    FakeBacking backing;
    backing.refill_from_pages(FakeBacking::CAPACITY);
    Cache cache{backing};

    usize const pages{backing.page_operations()};
    REQUIRE(pages == 1);

    Bulk held;
    REQUIRE(take(cache, held).has_value());
    REQUIRE(held.count == Cache::k_bulk);

    // The steady state of a packet path that owns one bulk: return it, take it
    // back, 32 times over.
    for (usize round{0}; round < 32; ++round)
    {
        cache.put(held.live());

        Bulk next;
        REQUIRE(take(cache, next).has_value());
        REQUIRE(next.count == Cache::k_bulk);
        CHECK(same_objects(next, held));
    }

    // Not one page, and not one object taken from the backing after the first
    // refill: the cache absorbed the whole loop.
    CHECK(backing.page_operations() == pages);
    CHECK(backing.take_calls() == Cache::k_cache_capacity);
}

// ---------------------------------------------------------------------------
// The shipped pool is a legal backing
// ---------------------------------------------------------------------------

TEST_CASE("a pool is a backing store")
{
    Pool<Slot, 64> slots;
    PooledCache cache{slots};

    Bulk bulk;
    auto const result{cache.get(Span<Slot*>(bulk.items, PooledCache::k_bulk))};
    REQUIRE(result.has_value());
    CHECK(result.value() == PooledCache::k_bulk);

    bulk.count = result.value();
    CHECK(all_non_null(bulk));
    CHECK(all_distinct(bulk));

    // And a recycled bulk comes straight back out of the pool's cache.
    cache.put(bulk.live());

    Bulk again;
    auto const second{cache.get(Span<Slot*>(again.items, PooledCache::k_bulk))};
    REQUIRE(second.has_value());
    again.count = second.value();
    CHECK(same_objects(again, bulk));
}

// ---------------------------------------------------------------------------
// The bulk size is pinned in the type
// ---------------------------------------------------------------------------

TEST_CASE("a request for less than a bulk, or a put of more, traps")
{
    FakeBacking backing;
    backing.refill_from_pages(64);
    Cache cache{backing};

    Slot* items[Cache::k_bulk + 1]{};

    CHECK(dreadstd_test::dies_by_signal(
        [&] -> void
        { (void)cache.get(Span<Slot*>(items, Cache::k_bulk - 1)); }));
    CHECK(dreadstd_test::dies_by_signal(
        [&] -> void
        { cache.put(Span<Slot* const>(items, Cache::k_bulk + 1)); }));
}
