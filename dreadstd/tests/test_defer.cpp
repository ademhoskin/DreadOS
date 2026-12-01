// Tests for dreadstd::core::defer and dreadstd::core::scope_exit -- run a
// callable at scope exit.
//
// Written from the header's contract: the action runs exactly once, on
// destruction or on `release()`, and a moved-from guard runs nothing. A death
// test cannot prove "exactly once" in a normal binary -- the failure is a
// second call, not a crash -- so every case below counts calls instead.
//
// The compile-time half is the type's shape: move-only, not assignable, and
// constrained to a callable whose `operator()` is `noexcept`.

#include <dreadstd/core/defer.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/widths.hpp>

#include <doctest/doctest.h>

using dreadstd::core::defer;
using dreadstd::core::ScopeExit;
using dreadstd::core::u32;
using dreadstd::core::usize;

namespace
{
/// A callable with the required shape, and a name a `static_assert` can
/// mention.
struct NoexceptAction
{
    u32* counter;  ///< incremented when the action runs

    auto operator()() noexcept -> void
    {
        ++*counter;
    }
};

/// The same shape with no capture, so the guard's own bytes are visible.
struct EmptyAction
{
    auto operator()() noexcept -> void
    {
    }
};

/// A callable whose call can throw: refused at construction.
struct ThrowingAction
{
    auto operator()() -> void
    {
    }
};

/// Free functions are the other callable shape; a `noexcept` one is accepted.
u32 g_runs{0};

auto free_action() noexcept -> void
{
    ++g_runs;
}

template<typename F>
concept IsGuard = requires { typename ScopeExit<F>; };

template<typename F>
concept Deferable = requires(F&& action) { defer(static_cast<F&&>(action)); };

template<typename F>
concept CopyConstructible = requires(F const& other) { F(other); };

template<typename F>
concept MoveConstructible = requires(F&& other) { F(static_cast<F&&>(other)); };

template<typename F>
concept MoveAssignable =
    requires(F& target, F&& source) { target = static_cast<F&&>(source); };

template<typename F>
concept DefaultConstructible = requires { F{}; };
}  // namespace

// ---------------------------------------------------------------------------
// The callable constraint: noexcept, and only noexcept
// ---------------------------------------------------------------------------

static_assert(IsGuard<NoexceptAction>,
              "a noexcept callable is the accepted shape");
static_assert(IsGuard<EmptyAction>);
static_assert(!IsGuard<ThrowingAction>, "a callable that may throw is refused");

static_assert(Deferable<NoexceptAction>,
              "defer is the constructor call sites use");
static_assert(!Deferable<ThrowingAction>,
              "and it refuses the throwing callable too");

// A `noexcept` function pointer is a callable of the same shape.
static_assert(Deferable<decltype(&free_action)>);

// ---------------------------------------------------------------------------
// Shape: move-only, not assignable, not default constructible
// ---------------------------------------------------------------------------

using Guard = ScopeExit<NoexceptAction>;

static_assert(!CopyConstructible<Guard>,
              "a guard is the only owner of its action");
static_assert(MoveConstructible<Guard>, "ownership moves");
static_assert(!MoveAssignable<Guard>,
              "a closure is not assignable; an assignment has no policy");
static_assert(!DefaultConstructible<Guard>,
              "a guard without an action is not a guard");

// The callable is stored inline: one flag on top of it, plus that flag's
// padding. An empty callable costs one byte, so the guard is two.
static_assert(sizeof(ScopeExit<EmptyAction>) == 2,
              "an empty callable and the active flag, nothing else");
static_assert(
    sizeof(ScopeExit<NoexceptAction>) == 2 * sizeof(usize),
    "a pointer-sized callable plus the flag, padded to the pointer alignment");
static_assert(alignof(ScopeExit<NoexceptAction>) == alignof(NoexceptAction),
              "the guard adds no alignment");

// ---------------------------------------------------------------------------
// The counter proofs: exactly once, on each path
// ---------------------------------------------------------------------------

TEST_CASE("the action runs once when the scope exits")
{
    u32 runs{0};
    {
        auto guard{defer([&runs]() noexcept -> void { ++runs; })};
        CHECK(runs == 0);
    }
    CHECK(runs == 1);
}

TEST_CASE("release runs the action early, and only once")
{
    u32 runs{0};
    {
        auto guard{defer([&runs]() noexcept -> void { ++runs; })};
        guard.release();
        CHECK(runs == 1);

        guard.release();
        CHECK(runs == 1);
    }
    CHECK(runs == 1);
}

TEST_CASE("a moved-from guard does not run the action a second time")
{
    u32 runs{0};
    {
        auto first{defer([&runs]() noexcept -> void { ++runs; })};
        CHECK(runs == 0);

        auto second{static_cast<decltype(first)&&>(first)};
        CHECK(runs == 0);
    }
    CHECK(runs == 1);
}

TEST_CASE("the destination of a move owns the action")
{
    u32 runs{0};
    {
        auto first{defer([&runs]() noexcept -> void { ++runs; })};
        auto second{static_cast<decltype(first)&&>(first)};
        second.release();
        CHECK(runs == 1);
    }
    CHECK(runs == 1);
}

TEST_CASE("an early return still runs the action")
{
    u32 runs{0};
    auto body{[&runs](bool leave_early) noexcept -> u32
              {
                  auto guard{defer([&runs]() noexcept -> void { ++runs; })};
                  if (leave_early)
                  {
                      return 7;
                  }
                  return 9;
              }};

    CHECK(body(true) == 7);
    CHECK(runs == 1);

    CHECK(body(false) == 9);
    CHECK(runs == 2);
}

TEST_CASE("a function pointer is a callable")
{
    g_runs = 0;
    {
        auto guard{defer(&free_action)};
        CHECK(g_runs == 0);
    }
    CHECK(g_runs == 1);
}

TEST_CASE("an lvalue callable is copied into the guard")
{
    u32 runs{0};
    NoexceptAction action{&runs};
    {
        auto guard{defer(action)};
        CHECK(runs == 0);
    }
    CHECK(runs == 1);
}

TEST_CASE("CTAD names the callable type")
{
    u32 runs{0};
    {
        ScopeExit guard{[&runs]() noexcept -> void { ++runs; }};
        CHECK(runs == 0);
    }
    CHECK(runs == 1);
}
