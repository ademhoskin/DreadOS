// Tests for dreadstd::mm::pool -- a fixed free list over N inline objects.
//
// Written from the header's contract: exhaustion, release and reacquisition of
// the same slot, the RAII owner's moves, and the documented layout. The pool
// hands out raw pointers, so a test can compare them; the owner wraps the same
// pointer without changing it.

#include <dreadstd/core/widths.hpp>
#include <dreadstd/mm/pool.hpp>

#include <type_traits>
#include <utility>

#include <doctest/doctest.h>

using dreadstd::mm::Pool;
using dreadstd::mm::Pooled;

namespace
{
using dreadstd::core::u32;

/// A payload whose value proves the test is looking at the slot it acquired.
struct Slot
{
    u32 value;
};
}  // namespace

// ---------------------------------------------------------------------------
// Layout and ownership shape
// ---------------------------------------------------------------------------

// `Pooled<T>` is the pool pointer plus the slot: two words, and no capacity.
static_assert(sizeof(Pooled<int>) == 2 * sizeof(int*),
              "an owner is its pool and its slot");
static_assert(sizeof(Pooled<Slot>) == 2 * sizeof(Slot*),
              "the slot type does not change it");
static_assert(alignof(Pooled<int>) == alignof(int*),
              "and it carries the pointer alignment");

// Move-only: the whole point is that one object releases the slot.
static_assert(!std::is_copy_constructible_v<Pooled<int>>,
              "a Pooled cannot be copied");
static_assert(std::is_move_constructible_v<Pooled<int>>, "but it can be moved");

// ---------------------------------------------------------------------------
// Exhaustion
// ---------------------------------------------------------------------------

TEST_CASE("a pool of N slots hands out N and then reports exhaustion")
{
    using dreadstd::mm::PoolError;

    Pool<int, 3> slots;

    int* const first{slots.try_acquire()};
    int* const second{slots.try_acquire()};
    int* const third{slots.try_acquire()};

    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    REQUIRE(third != nullptr);
    CHECK(first != second);
    CHECK(second != third);

    CHECK(slots.try_acquire() == nullptr);

    auto const checked{slots.acquire()};
    REQUIRE_FALSE(checked.has_value());
    CHECK(checked.error() == PoolError::Exhausted);
}

TEST_CASE("releasing one slot makes exactly one acquisition possible")
{
    Pool<int, 2> slots;
    int* const first{slots.try_acquire()};
    int* const second{slots.try_acquire()};
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    REQUIRE(slots.try_acquire() == nullptr);

    slots.release(first);
    CHECK(slots.try_acquire() == first);
    CHECK(slots.try_acquire() == nullptr);
}

TEST_CASE("acquire returns a usable slot")
{
    Pool<int, 1> slots;
    auto const result{slots.acquire()};
    REQUIRE(result.has_value());

    int* const item{result.value()};
    *item = 7;
    CHECK(*item == 7);

    slots.release(item);
}

// ---------------------------------------------------------------------------
// Reacquisition returns the same storage
// ---------------------------------------------------------------------------

TEST_CASE("a released slot is the slot handed out next")
{
    Pool<Slot, 2> slots;
    Slot* const item{slots.try_acquire()};
    REQUIRE(item != nullptr);

    item->value = 42;
    slots.release(item);

    Slot* const again{slots.try_acquire()};
    CHECK(again == item);
    // The pool does not reset the payload: the previous borrower's value is
    // still there, which is the documented cost of not running T's destructor.
    CHECK(again->value == 42);

    slots.release(again);
}

// ---------------------------------------------------------------------------
// Pooled: move semantics and destruction
// ---------------------------------------------------------------------------

TEST_CASE("a moved-from Pooled is empty and does not release")
{
    Pool<int, 2> slots;
    int* const raw{slots.try_acquire()};
    int* const other{slots.try_acquire()};
    REQUIRE(raw != nullptr);
    REQUIRE(other != nullptr);

    {
        auto first{slots.adopt(raw)};
        auto second{std::move(first)};
        CHECK(second.get() == raw);
    }

    // `other` is still acquired, so the only free slot is the one `second`'s
    // destructor returned. A moved-from `first` that released it too would make
    // the second acquisition below hand out the same pointer instead of null.
    CHECK(slots.try_acquire() == raw);
    CHECK(slots.try_acquire() == nullptr);
}

TEST_CASE("move assignment returns the target's slot before adopting")
{
    Pool<int, 2> slots;
    int* const first_raw{slots.try_acquire()};
    int* const second_raw{slots.try_acquire()};
    REQUIRE(first_raw != nullptr);
    REQUIRE(second_raw != nullptr);

    {
        auto first{slots.adopt(first_raw)};
        auto second{slots.adopt(second_raw)};

        first = std::move(second);
        CHECK(first.get() == second_raw);
    }

    // `first_raw` was returned by the assignment, `second_raw` by the
    // destructor; both are free again, and the stack hands the last one back
    // first. The third acquisition must find nothing: a moved-from `second`
    // that released `second_raw` again would leave a duplicate in the stack.
    CHECK(slots.try_acquire() == second_raw);
    CHECK(slots.try_acquire() == first_raw);
    CHECK(slots.try_acquire() == nullptr);
}

TEST_CASE("Pooled::release transfers the slot instead of returning it")
{
    Pool<int, 1> slots;
    int* const raw{slots.try_acquire()};
    REQUIRE(raw != nullptr);

    auto owner{slots.adopt(raw)};
    int* const handed_back{owner.release()};

    CHECK(handed_back == raw);
    CHECK_FALSE(static_cast<bool>(owner));
    // Not returned by the owner: the pool is still exhausted until release().
    CHECK(slots.try_acquire() == nullptr);

    slots.release(handed_back);
    CHECK(slots.try_acquire() == raw);
}

TEST_CASE("destroying a Pooled returns its slot on every path")
{
    Pool<int, 1> slots;
    {
        auto const result{slots.acquire()};
        REQUIRE(result.has_value());
        auto owner{slots.adopt(result.value())};
        CHECK(static_cast<bool>(owner));
    }
    CHECK(slots.try_acquire() != nullptr);
}

TEST_CASE("operator-> and operator* reach the slot")
{
    Pool<Slot, 1> slots;
    Slot* const raw{slots.try_acquire()};
    REQUIRE(raw != nullptr);
    raw->value = 3;

    auto owner{slots.adopt(raw)};
    CHECK(owner->value == 3);
    (*owner).value = 5;
    CHECK(raw->value == 5);
}
