// Tests for dreadstd::net::credits<N> -- the bounded send-slot counter.
//
// The compile-time facts are the type's shape: one atomic word for every `N`,
// non-copyable, and a capacity that is a constant. The runtime tests cover the
// boundary values of `try_acquire` and `release`, and one concurrent case whose
// assertion is deterministic because nothing returns a credit: the two threads
// together can only ever take exactly `N`.

#include <dreadstd/core/widths.hpp>
#include <dreadstd/net/credits.hpp>

#include <atomic>
#include <thread>
#include <type_traits>

#include <doctest/doctest.h>

using dreadstd::net::detail::CreditCounter;
using dreadstd::net::Credits;

// ---------------------------------------------------------------------------
// Compile-time: one counter, no copies, a constant capacity
// ---------------------------------------------------------------------------

static_assert(!std::is_copy_constructible_v<Credits<4>>,
              "a copied counter would fork the count");
static_assert(!std::is_copy_assignable_v<Credits<4>>,
              "a copy would fork the count");
static_assert(std::is_base_of_v<CreditCounter, Credits<4>>,
              "credits<N> is the counter with a compile-time bound");
static_assert(Credits<4>::capacity() == 4,
              "the capacity is the template argument");
static_assert(Credits<1>::capacity() == 1, "a one-credit pool is legal");

// ---------------------------------------------------------------------------
// Boundaries: empty, full, zero, and more than there is
// ---------------------------------------------------------------------------

TEST_CASE("a fresh pool holds exactly its capacity")
{
    Credits<4> pool{};
    CHECK(pool.available() == 4);
}

TEST_CASE("try_acquire takes all, some, none, or refuses")
{
    Credits<4> pool{};

    SUBCASE("the whole pool at once")
    {
        CHECK(pool.try_acquire(4));
        CHECK(pool.available() == 0);
        CHECK_FALSE(pool.try_acquire(1));
    }

    SUBCASE("one at a time down to empty")
    {
        CHECK(pool.try_acquire(1));
        CHECK(pool.try_acquire(1));
        CHECK(pool.try_acquire(1));
        CHECK(pool.try_acquire(1));
        CHECK(pool.available() == 0);
        CHECK_FALSE(pool.try_acquire(1));
        CHECK(pool.available() == 0);
    }

    SUBCASE("zero takes nothing and succeeds")
    {
        CHECK(pool.try_acquire(0));
        CHECK(pool.available() == 4);
    }

    SUBCASE("more than the pool is not a partial take")
    {
        CHECK_FALSE(pool.try_acquire(5));
        CHECK(pool.available() == 4);
    }

    SUBCASE("more than what is left is not a partial take")
    {
        CHECK(pool.try_acquire(3));
        CHECK_FALSE(pool.try_acquire(2));
        CHECK(pool.available() == 1);
    }
}

TEST_CASE("release returns what try_acquire took")
{
    Credits<4> pool{};

    CHECK(pool.try_acquire(4));
    CHECK(pool.available() == 0);
    pool.release(1);
    CHECK(pool.available() == 1);
    pool.release(3);
    CHECK(pool.available() == 4);
    CHECK(pool.try_acquire(4));
}

TEST_CASE("releasing zero changes nothing")
{
    Credits<4> pool{};
    REQUIRE(pool.try_acquire(4));
    CHECK(pool.available() == 0);
    pool.release(0);
    CHECK(pool.available() == 0);
}

TEST_CASE("a one-credit pool has a single slot")
{
    Credits<1> pool{};
    CHECK(pool.try_acquire(1));
    CHECK_FALSE(pool.try_acquire(1));
    pool.release(1);
    CHECK(pool.try_acquire(1));
}

// ---------------------------------------------------------------------------
// Concurrency: nothing returns a credit, so the total taken is exactly N
// ---------------------------------------------------------------------------

TEST_CASE("two threads never take more than the capacity")
{
    using dreadstd::core::usize;
    Credits<1000> pool{};
    std::atomic<usize> taken{0};

    auto const drain{[&pool, &taken] -> void
                     {
                         usize local{0};
                         while (pool.try_acquire(1))
                         {
                             ++local;
                         }
                         taken.fetch_add(local);
                     }};

    std::thread first{drain};
    std::thread second{drain};
    first.join();
    second.join();

    CHECK(taken.load() == Credits<1000>::capacity());
    CHECK(pool.available() == 0);
}
