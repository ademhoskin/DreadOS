// Tests for dreadstd::sync::irq_guard -- masking interrupts for a scope,
// through a caller supplied architecture.
//
// The architecture is a fake: a masking call is a log entry, and each
// `disable()` hands back a different state, so the test can read the order back
// and tell the restores apart. That is the only way to observe "restore exactly
// once, in the reverse order of nesting" from outside: the real thing is a
// hardware register and a kernel that owns the interrupt controller.
//
// The refusals are asked through the concept, not through a compile-fail case:
// `IrqArch` is a constraint, so `!IrqArch<T>` answers whether the guard would
// reject the architecture, and a passing test can never prove a rejection.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/sync/irq.hpp>

#include <type_traits>

#include <doctest/doctest.h>

using dreadstd::sync::IrqGuard;

namespace
{
using dreadstd::core::Array;
using dreadstd::sync::IrqArch;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::usize;

/// Room for the deepest case below, which records six calls.
constexpr usize LOG_CAPACITY{16};

/// The first state `disable()` hands back, and the step between states, so
/// every masking call in one case returns a value no other call returns.
constexpr u64 FIRST_STATE{0x100};
constexpr u64 STATE_STEP{0x10};

/// One call the fake architecture recorded.
struct Event
{
    char kind;  ///< `'d'` for `disable`, `'r'` for `restore`
    u64 state;  ///< what `disable` produced, or what `restore` was given
};

Array<Event, LOG_CAPACITY> g_log{};
usize g_log_size{0};
u64 g_next_state{FIRST_STATE};

auto reset_log() -> void
{
    g_log_size   = 0;
    g_next_state = FIRST_STATE;
}

auto record(char kind, u64 state) -> void
{
    if (g_log_size < LOG_CAPACITY)
    {
        g_log[g_log_size] = Event{.kind = kind, .state = state};
        ++g_log_size;
    }
}

/// @param kind `'d'` or `'r'`
/// @return how many calls of that kind the log holds
[[nodiscard]] auto count_of(char kind) -> usize
{
    usize total{0};
    for (usize index{0}; index < g_log_size; ++index)
    {
        if (g_log[index].kind == kind)
        {
            ++total;
        }
    }
    return total;
}

/// The architecture under test: masking is a log entry.
struct FakeArch
{
    /// @return a state no other call in the same case returned
    [[nodiscard]] static auto disable() noexcept -> u64
    {
        u64 const state{g_next_state};
        g_next_state += STATE_STEP;
        record('d', state);
        return state;
    }

    /// @param state the value the matching `disable` returned
    static auto restore(u64 state) noexcept -> void
    {
        record('r', state);
    }
};

/// Not `noexcept`: a scope guard's destructor cannot report a failure, so an
/// architecture that can fail has no place here.
struct ThrowingDisable
{
    static auto disable() -> u64;
    static auto restore(u64 state) noexcept -> void;
};

/// The same refusal on the restoring side.
struct ThrowingRestore
{
    static auto disable() noexcept -> u64;
    static auto restore(u64 state) -> void;
};

/// A state that is not a `u64`: the concept requires the exact type, so no
/// architecture has to widen or narrow its own format to fit.
struct NarrowState
{
    static auto disable() noexcept -> u32;
    static auto restore(u32 state) noexcept -> void;
};

/// Half the contract: a state can be saved but never put back.
struct MissingRestore
{
    static auto disable() noexcept -> u64;
};

static_assert(IrqArch<FakeArch>,
              "the fake architecture is the shape the header asks for");
static_assert(!IrqArch<ThrowingDisable>, "a failing disable is refused");
static_assert(!IrqArch<ThrowingRestore>, "a failing restore is refused");
static_assert(!IrqArch<NarrowState>, "the state is exactly u64");
static_assert(!IrqArch<MissingRestore>, "restore is not optional");

// Exactly once, by construction: the guard has no copy and no move, so there is
// no second object to restore the same state and no moved-from guard to restore
// it twice.
static_assert(!std::is_copy_constructible_v<IrqGuard<FakeArch>>,
              "a second owner would restore twice");
static_assert(!std::is_copy_assignable_v<IrqGuard<FakeArch>>,
              "same, on assignment");
static_assert(!std::is_move_constructible_v<IrqGuard<FakeArch>>,
              "a moved-from guard would still restore");
static_assert(!std::is_move_assignable_v<IrqGuard<FakeArch>>,
              "same, on move assignment");

/// Leaves its scope through `return` while a guard is live, which is the path
/// RAII exists for: the restore is not reached by falling off the end.
auto masked_scope_leaves_early() -> bool
{
    IrqGuard<FakeArch> guard;
    return g_log_size == 1;
}
}  // namespace

TEST_CASE("a guard restores the state its own disable returned")
{
    reset_log();
    {
        IrqGuard<FakeArch> guard;
        REQUIRE(g_log_size == 1);
        CHECK(g_log[0].kind == 'd');
        CHECK(g_log[0].state == FIRST_STATE);
    }
    REQUIRE(g_log_size == 2);
    CHECK(g_log[1].kind == 'r');
    CHECK(g_log[1].state == FIRST_STATE);
}

TEST_CASE("nested guards restore in reverse order, exactly once each")
{
    reset_log();
    {
        IrqGuard<FakeArch> outer;
        {
            IrqGuard<FakeArch> middle;
            {
                IrqGuard<FakeArch> inner;
                // Three disables, no restore: nothing has left its scope yet.
                REQUIRE(g_log_size == 3);
                CHECK(count_of('d') == 3);
                CHECK(count_of('r') == 0);
            }
            // The innermost guard is the one that restores first, with its own
            // state -- the reverse of the order the states were handed out.
            REQUIRE(g_log_size == 4);
            CHECK(g_log[3].kind == 'r');
            CHECK(g_log[3].state == FIRST_STATE + 2 * STATE_STEP);
        }
        REQUIRE(g_log_size == 5);
        CHECK(g_log[4].kind == 'r');
        CHECK(g_log[4].state == FIRST_STATE + STATE_STEP);
    }
    REQUIRE(g_log_size == 6);
    CHECK(g_log[5].kind == 'r');
    CHECK(g_log[5].state == FIRST_STATE);

    // Exactly once: three disables, three restores, no state restored twice.
    CHECK(count_of('d') == 3);
    CHECK(count_of('r') == 3);
}

TEST_CASE("sibling guards each restore their own state")
{
    reset_log();
    {
        IrqGuard<FakeArch> first;
    }
    {
        IrqGuard<FakeArch> second;
    }
    REQUIRE(g_log_size == 4);
    CHECK(g_log[1].state == g_log[0].state);
    CHECK(g_log[3].state == g_log[2].state);
    CHECK(g_log[2].state != g_log[0].state);
    CHECK(count_of('d') == count_of('r'));
}

TEST_CASE("leaving the scope by return still restores")
{
    reset_log();
    CHECK(masked_scope_leaves_early());
    REQUIRE(g_log_size == 2);
    CHECK(g_log[1].kind == 'r');
    CHECK(g_log[1].state == FIRST_STATE);
}
