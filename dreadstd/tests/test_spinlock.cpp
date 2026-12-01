// Tests for dreadstd::sync::spinlock -- test-and-set over one atomic flag,
// `try_lock`, and the interrupt-safe pair.
//
// Single-threaded cases first, because they are deterministic: the free/held
// transitions, the re-entrance the header says is not detected, and the
// interrupt pair observed through a fake architecture. The concurrent cases
// come after, and they run two shapes: `try_lock` from a second thread while
// this one holds (deterministic -- the answer cannot depend on timing), and
// four threads incrementing one plain counter under the lock (a detector: a
// broken lock loses increments, but the absence of a loss is not a proof of
// atomicity -- the release/acquire edges rest on `Atomic`'s constant-order
// helpers).
//
// The interrupt-order cases use the fake architecture to inspect the lock at
// the moment each masking call runs, so "disable before lock" and "unlock
// before restore" are observed rather than asserted in prose.
//
// Contention here is not seen by ThreadSanitizer: `just check-tsan` builds
// tests/tsan_ring.cpp only. These tests link Threads::Threads through the
// shared `tests` target, so they race for real, but a downgraded ordering would
// not be reported by them on x86-64 (TSO).

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/sync/irq.hpp>
#include <dreadstd/sync/spinlock.hpp>

#include <thread>
#include <type_traits>

#include <doctest/doctest.h>

using dreadstd::sync::Spinlock;
using dreadstd::core::u64;
using dreadstd::core::usize;

namespace
{
using dreadstd::core::Array;
using dreadstd::sync::IrqArch;

// Non-copyable: two lock objects over one flag would each believe they own it.
static_assert(!std::is_copy_constructible_v<Spinlock>,
              "a copied lock is two owners of one flag");
static_assert(!std::is_copy_assignable_v<Spinlock>, "same, on assignment");
// No destructor and no state to destroy: a lock can be a namespace-scope object
// with no initializer emitted for it.
static_assert(std::is_default_constructible_v<Spinlock>,
              "an unlocked lock needs no argument");
static_assert(std::is_trivially_destructible_v<Spinlock>,
              "a lock owns nothing to release");

/// The lock the fake architecture inspects. Set by the interrupt-order cases
/// and cleared afterwards; `nullptr` means "do not inspect", which is what the
/// concept queries below leave it as.
Spinlock* g_observed_lock{nullptr};

/// The state the fake architecture hands back and expects to be given again.
constexpr u64 SAVED_STATE{0xFEED'0000'0000'0001ull};

/// The masking calls, in order: `'d'` for `disable`, `'r'` for `restore`.
constexpr usize CALL_CAPACITY{8};
Array<char, CALL_CAPACITY> g_calls{};
usize g_call_count{0};

/// Whether the observed lock was free at the moment `disable` ran.
bool g_free_at_disable{false};

/// Whether the observed lock was free at the moment `restore` ran.
bool g_free_at_restore{false};

/// The state `restore` was handed.
u64 g_restored_state{0};

auto reset_observations() -> void
{
    g_call_count      = 0;
    g_free_at_disable = false;
    g_free_at_restore = false;
    g_restored_state  = 0;
}

auto record(char kind) -> void
{
    if (g_call_count < CALL_CAPACITY)
    {
        g_calls[g_call_count] = kind;
        ++g_call_count;
    }
}

/// @return whether the observed lock is free, leaving it exactly as it was
/// found
/// @note `try_lock` on a lock this thread already holds returns `false` without
/// changing anything, so the answer is the lock's state either way.
[[nodiscard]] auto observed_lock_is_free() -> bool
{
    if (g_observed_lock == nullptr)
    {
        return true;
    }
    if (!g_observed_lock->try_lock())
    {
        return false;
    }
    g_observed_lock->unlock();
    return true;
}

/// The architecture under test: masking is a call to the lock's observer, so
/// the order between masking and locking is what the tests read back.
struct FakeArch
{
    /// @return `SAVED_STATE`
    [[nodiscard]] static auto disable() noexcept -> u64
    {
        record('d');
        g_free_at_disable = observed_lock_is_free();
        return SAVED_STATE;
    }

    /// @param state the value the matching `disable` returned
    static auto restore(u64 state) noexcept -> void
    {
        record('r');
        g_free_at_restore = observed_lock_is_free();
        g_restored_state  = state;
    }
};

static_assert(IrqArch<FakeArch>,
              "the irq-save pair needs the architecture concept");
}  // namespace

// ---------------------------------------------------------------------------
// Single-threaded: the free and held transitions
// ---------------------------------------------------------------------------

TEST_CASE("try_lock takes a free lock and reports the held one")
{
    Spinlock lock{};
    CHECK(lock.try_lock());
    // Already held, by this thread. Not a re-entrance check -- the lock has no
    // owner word -- so the answer is simply "no".
    CHECK_FALSE(lock.try_lock());
    lock.unlock();
    CHECK(lock.try_lock());
    lock.unlock();
}

TEST_CASE("lock and unlock leave the lock free for the next acquirer")
{
    Spinlock lock{};
    lock.lock();
    CHECK_FALSE(lock.try_lock());
    lock.unlock();
    CHECK(lock.try_lock());
    lock.unlock();
}

// ---------------------------------------------------------------------------
// The interrupt-safe pair: mask, then lock; unlock, then restore
// ---------------------------------------------------------------------------

TEST_CASE("lock_irqsave masks before locking and unlock_irqsave restores after "
          "unlocking")
{
    Spinlock lock{};
    reset_observations();
    g_observed_lock = &lock;

    u64 const state{lock.lock_irqsave<FakeArch>()};
    // The state is the one the architecture handed back, untouched.
    CHECK(state == SAVED_STATE);
    // The lock is held for the whole masked region.
    CHECK_FALSE(lock.try_lock());

    lock.unlock_irqsave<FakeArch>(state);
    g_observed_lock = nullptr;

    REQUIRE(g_call_count == 2);
    CHECK(g_calls[0] == 'd');
    CHECK(g_calls[1] == 'r');
    // disable ran while the lock was still free, and restore ran only after the
    // unlock: the other order is the deadlock this pair exists to prevent.
    CHECK(g_free_at_disable);
    CHECK(g_free_at_restore);
    CHECK(g_restored_state == SAVED_STATE);

    // And the lock is usable again afterwards.
    CHECK(lock.try_lock());
    lock.unlock();
}

// ---------------------------------------------------------------------------
// Concurrent: mutual exclusion, and a competing try_lock
// ---------------------------------------------------------------------------

TEST_CASE("try_lock from another thread fails while this one holds the lock")
{
    Spinlock lock{};
    lock.lock();

    bool worker_acquired{true};
    std::thread worker([&lock, &worker_acquired] -> void
                       { worker_acquired = lock.try_lock(); });
    worker.join();

    // Deterministic: this thread holds the lock across the whole of the
    // worker's run, so the answer cannot depend on which thread got there
    // first.
    CHECK_FALSE(worker_acquired);
    lock.unlock();
}

TEST_CASE("mutual exclusion: four threads increment one plain counter")
{
    constexpr usize THREAD_COUNT{4};
    constexpr u64 INCREMENTS{20'000};

    Spinlock lock{};
    u64 counter{0};  // deliberately not atomic: the lock is the only ordering

    auto body{[&lock, &counter] -> void
              {
                  for (u64 count{0}; count < INCREMENTS; ++count)
                  {
                      lock.lock();
                      ++counter;
                      lock.unlock();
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

    // A lock that is not mutually exclusive loses increments here; a correct
    // one cannot. This is a detector, not a proof of the ordering.
    CHECK(counter == THREAD_COUNT * INCREMENTS);
}
