// Tests for dreadstd::sync::once -- exactly one callable execution, with no
// lock and no allocation.
//
// The single-threaded cases prove the two obvious paths: the first call runs
// and every later call does not. The concurrent case is a detector for the
// state machine: a broken compare-exchange that lets two callers win runs the
// counter twice, and a missing release/acquire edge can let a waiter return
// before the initialisation is visible. ThreadSanitizer drives the same shape
// in tests/tsan_sync.cpp, where a downgraded ordering can actually be reported.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/sync/atomic.hpp>
#include <dreadstd/sync/once.hpp>

#include <thread>
#include <type_traits>

#include <doctest/doctest.h>

using dreadstd::sync::Once;
using dreadstd::core::u32;

namespace
{
/// A callable with the required shape.
struct NoexceptAction
{
    u32* counter;  ///< incremented when the action runs

    auto operator()() noexcept -> void
    {
        ++*counter;
    }
};

/// A callable whose call may throw: refused by `call_once`.
struct ThrowingAction
{
    auto operator()() -> void
    {
    }
};

template<typename F>
concept CallableOnce = requires(Once& flag, F&& action) {
    flag.call_once(static_cast<F&&>(action));
};

static_assert(!std::is_copy_constructible_v<Once>,
              "two flags would run two callables");
static_assert(!std::is_copy_assignable_v<Once>, "same, on assignment");
static_assert(std::is_default_constructible_v<Once>,
              "an uninitialised flag needs no argument");
static_assert(std::is_trivially_destructible_v<Once>,
              "a flag owns nothing to release");
static_assert(CallableOnce<NoexceptAction>,
              "a noexcept callable is the accepted shape");
static_assert(!CallableOnce<ThrowingAction>,
              "a throwing callable would leave the state running");
}  // namespace

TEST_CASE("the first call runs and every later call does not")
{
    Once flag{};
    u32 runs{0};

    CHECK_FALSE(flag.is_done());
    flag.call_once(NoexceptAction{.counter = &runs});
    CHECK(runs == 1);
    CHECK(flag.is_done());

    flag.call_once(NoexceptAction{.counter = &runs});
    CHECK(runs == 1);
}

TEST_CASE("a losing caller does not invoke its own callable")
{
    Once flag{};
    u32 first_runs{0};
    u32 second_runs{0};

    flag.call_once(NoexceptAction{.counter = &first_runs});
    flag.call_once(NoexceptAction{.counter = &second_runs});

    CHECK(first_runs == 1);
    CHECK(second_runs == 0);
}

TEST_CASE("many threads racing produce exactly one execution")
{
    using dreadstd::core::Array;
    using dreadstd::sync::Atomic;
    using dreadstd::core::usize;

    constexpr usize THREAD_COUNT{8};

    Once flag{};
    Atomic<u32> runs{};
    Atomic<bool> start{};

    auto body{[&flag, &runs, &start]() -> void
              {
                  while (!start.load_acquire())
                  {
                  }
                  flag.call_once([&runs]() noexcept -> void
                                 { (void)runs.fetch_add_acq_rel(1); });
              }};

    Array<std::thread, THREAD_COUNT> threads{};
    for (auto& thread : threads)
    {
        thread = std::thread(body);
    }

    start.store_release(true);
    for (auto& thread : threads)
    {
        thread.join();
    }

    CHECK(flag.is_done());
    CHECK(runs.load_acquire() == 1);
}
