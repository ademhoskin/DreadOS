// Tests for dreadstd::sync::Locked<T> and Locked<T>::Guard -- a value reachable
// only while its lock is held.
//
// The compile-time half is the point of the type: `Locked` has no public way to
// touch the value, and the guard is the only key. The single-threaded cases
// cover ownership and try-lock; the concurrent case is a mutual-exclusion
// detector, not a proof of the ordering. This translation unit is also the one
// CMake compiles with -Wthread-safety, so the capability annotations on the
// type are checked rather than asserted.

#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/sync/locked.hpp>

#include <thread>
#include <type_traits>
#include <utility>

#include <doctest/doctest.h>

using dreadstd::sync::Locked;
using dreadstd::core::u32;

namespace
{
template<typename T>
concept Dereferenceable = requires(Locked<T>& locked) { *locked; };

template<typename T>
concept HasGet = requires(Locked<T>& locked) { locked.get(); };

template<typename T>
concept HasValue = requires(Locked<T>& locked) { locked.value(); };

template<typename T>
concept HasMember = requires(Locked<T>& locked) { locked.m_value; };

static_assert(!Dereferenceable<u32>,
              "the value is not reachable without a guard");
static_assert(!HasGet<u32>, "there is no raw accessor on Locked");
static_assert(!HasValue<u32>, "no second spelling of the raw accessor");
static_assert(!HasMember<u32>, "the value is private");
static_assert(!std::is_copy_constructible_v<Locked<u32>>,
              "a copied lock protects two values");
static_assert(!std::is_copy_assignable_v<Locked<u32>>, "same, on assignment");
static_assert(!std::is_move_constructible_v<Locked<u32>>,
              "a move invalidates a live guard");
static_assert(!std::is_move_assignable_v<Locked<u32>>, "same, on assignment");
static_assert(std::is_default_constructible_v<Locked<u32>>,
              "a default value is a valid value");
static_assert(!std::is_copy_constructible_v<Locked<u32>::Guard>,
              "two guards would unlock twice");
static_assert(!std::is_move_constructible_v<Locked<u32>::Guard>,
              "a moved-from guard would have to decide who unlocks");
static_assert(noexcept(std::declval<Locked<u32>&>().lock()),
              "the fast path does not throw");
}  // namespace

TEST_CASE("a guard writes the value and releases it at scope exit")
{
    Locked<u32> locked{41};
    {
        // the thread-safety analysis does not track a capability through braced
        // init
        auto guard(locked.lock());
        REQUIRE(static_cast<bool>(guard));
        CHECK(*guard == 41);
        *guard = 42;
        CHECK(guard.get() != nullptr);
        *guard.get() += 1;
    }

    // The next guard sees the previous guard's writes.
    auto guard(locked.lock());
    CHECK(*guard == 43);
}

TEST_CASE("try_lock on a free lock owns it and on a held lock is empty")
{
    Locked<u32> locked{5};
    {
        auto guard(locked.lock());

        auto second(locked.try_lock());
        CHECK_FALSE(static_cast<bool>(second));
        CHECK(second.get() == nullptr);
    }

    auto third(locked.try_lock());
    REQUIRE(static_cast<bool>(third));
    CHECK(*third == 5);
    *third = 6;
}

TEST_CASE("try_lock from another thread fails while this one holds it")
{
    Locked<u32> locked{7};
    auto guard(locked.lock());

    bool second_acquired{true};
    std::thread worker(
        [&locked, &second_acquired]() -> void
        {
            auto second(locked.try_lock());
            second_acquired = static_cast<bool>(second);
        });
    worker.join();

    CHECK_FALSE(second_acquired);
    CHECK(*guard == 7);
}

TEST_CASE("mutual exclusion: four threads increment one guarded counter")
{
    using dreadstd::core::u64;
    using dreadstd::core::usize;
    constexpr usize THREAD_COUNT{4};
    constexpr u64 INCREMENTS{20'000};

    Locked<u64> locked{0};

    auto body{[&locked]() -> void
              {
                  for (u64 count{0}; count < INCREMENTS; ++count)
                  {
                      auto guard(locked.lock());
                      ++*guard;
                  }
              }};

    std::thread first(body);
    std::thread second(body);
    std::thread third(body);
    std::thread fourth(body);
    first.join();
    second.join();
    third.join();
    fourth.join();

    auto guard(locked.lock());
    CHECK(*guard == THREAD_COUNT * INCREMENTS);
}
