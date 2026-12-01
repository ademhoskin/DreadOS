// Tests for dreadstd::sync::atomic -- atomics over the compiler builtins, not
// `<atomic>`.
//
// **Atomic operations are not `constexpr`.** `Atomic` holds its initial value
// in a constant expression, but `load`, `store`, `exchange`, `fetch_add` and
// `compare_exchange` run only at runtime; a `static_assert` cannot read an
// atomic. The compile-time assertions below are about types and lock freedom,
// and every value check is a runtime `CHECK`. Nothing here pretends otherwise.
//
// Lock freedom is asserted for the widths a kernel actually puts in an atomic.

#include <dreadstd/core/widths.hpp>
#include <dreadstd/sync/atomic.hpp>

#include <type_traits>

#include <doctest/doctest.h>

using dreadstd::sync::Atomic;
using dreadstd::sync::detail::atomic_order;
using dreadstd::sync::AtomicValue;
using dreadstd::sync::Order;
using dreadstd::core::u16;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;

// ---------------------------------------------------------------------------
// Compile-time: the widths are always lock-free, so no libatomic call appears
// ---------------------------------------------------------------------------

static_assert(__atomic_always_lock_free(sizeof(u8), nullptr),
              "u8 atomics are lock-free");
static_assert(__atomic_always_lock_free(sizeof(u16), nullptr),
              "u16 atomics are lock-free");
static_assert(__atomic_always_lock_free(sizeof(u32), nullptr),
              "u32 atomics are lock-free");
static_assert(__atomic_always_lock_free(sizeof(u64), nullptr),
              "u64 atomics are lock-free");
static_assert(__atomic_always_lock_free(sizeof(void*), nullptr),
              "pointer atomics are lock-free");

// A trivially copyable value is the input contract; the wrapper itself stays
// one value wide, so a load is a load, not a copy through a lock.
static_assert(sizeof(Atomic<u8>) == sizeof(u8), "the wrapper adds no storage");
static_assert(sizeof(Atomic<u64>) == sizeof(u64),
              "the wrapper adds no storage");
static_assert(std::is_trivially_copyable_v<u64>,
              "the value contract the header asserts");

// The constraint is a concept, so the refusals are assertable: a type that is
// not lock-free at its size, and a type whose alignment cannot carry an atomic
// access, are both rejected at the template parameter.
struct Packed
{
    u64 whole;
} __attribute__((packed));

static_assert(AtomicValue<u8> &&
              AtomicValue<u16> &&
              AtomicValue<u32> &&
              AtomicValue<u64>);
static_assert(AtomicValue<void*>);
static_assert(!AtomicValue<Packed>,
              "under-aligned 8-byte type must be refused");
static_assert(!AtomicValue<u8[3]>, "a 3-byte type is not lock-free");

// The mapping is the part a test can pin: every enumerator must reach its own
// compiler constant, or two orderings silently mean the same thing.
static_assert(atomic_order(Order::Relaxed) == __ATOMIC_RELAXED);
static_assert(atomic_order(Order::Acquire) == __ATOMIC_ACQUIRE);
static_assert(atomic_order(Order::Release) == __ATOMIC_RELEASE);
static_assert(atomic_order(Order::AcqRel) == __ATOMIC_ACQ_REL);
static_assert(atomic_order(Order::SeqCst) == __ATOMIC_SEQ_CST);

TEST_CASE("a default-constructed atomic holds T{}")
{
    Atomic<u32> value;
    CHECK(value.load_relaxed() == 0);
}

// ---------------------------------------------------------------------------
// Runtime: load and store
// ---------------------------------------------------------------------------

TEST_CASE("load reads the initial value and store publishes a new one")
{
    Atomic<u32> value{u32{7}};
    CHECK(value.load(Order::Relaxed) == u32{7});

    value.store(u32{42}, Order::Release);
    CHECK(value.load(Order::Acquire) == u32{42});

    // `load` is const, so a const reference must be able to read the value.
    Atomic<u32> const& read_only{value};
    CHECK(read_only.load(Order::SeqCst) == u32{42});
}

TEST_CASE("every ordering a load accepts is usable")
{
    Atomic<u32> value{u32{1}};
    CHECK(value.load(Order::Relaxed) == u32{1});
    CHECK(value.load(Order::Acquire) == u32{1});
    CHECK(value.load(Order::SeqCst) == u32{1});
}

TEST_CASE("every ordering a store accepts is usable")
{
    Atomic<u32> value{};
    value.store(u32{1}, Order::Relaxed);
    CHECK(value.load(Order::Acquire) == u32{1});
    value.store(u32{2}, Order::Release);
    CHECK(value.load(Order::Acquire) == u32{2});
    value.store(u32{3}, Order::SeqCst);
    CHECK(value.load(Order::Acquire) == u32{3});
}

// ---------------------------------------------------------------------------
// Runtime: read-modify-write
// ---------------------------------------------------------------------------

TEST_CASE("exchange returns the value it replaced")
{
    Atomic<u32> value{u32{5}};
    CHECK(value.exchange(u32{9}, Order::AcqRel) == u32{5});
    CHECK(value.load(Order::Acquire) == u32{9});
}

TEST_CASE("fetch_add returns the previous value and wraps at the width")
{
    Atomic<u32> value{u32{10}};
    CHECK(value.fetch_add(u32{5}, Order::AcqRel) == u32{10});
    CHECK(value.load(Order::Acquire) == u32{15});
    CHECK(value.fetch_add(u32{0}, Order::Relaxed) == u32{15});

    Atomic<u8> boundary{u8{255}};
    CHECK(boundary.fetch_add(u8{1}, Order::SeqCst) == u8{255});
    CHECK(boundary.load(Order::Relaxed) == u8{0});
}

TEST_CASE("fetch_sub returns the previous value and wraps at the width")
{
    Atomic<u32> value{u32{10}};
    CHECK(value.fetch_sub(u32{5}, Order::AcqRel) == u32{10});
    CHECK(value.load(Order::Acquire) == u32{5});
    CHECK(value.fetch_sub(u32{0}, Order::Relaxed) == u32{5});

    Atomic<u8> boundary{u8{0}};
    CHECK(boundary.fetch_sub(u8{1}, Order::SeqCst) == u8{0});
    CHECK(boundary.load(Order::Relaxed) == u8{255});
}

// ---------------------------------------------------------------------------
// Runtime: compare_exchange, both arms
// ---------------------------------------------------------------------------

TEST_CASE("compare_exchange succeeds and leaves expected alone")
{
    Atomic<u32> value{u32{1}};
    u32 expected{1};
    CHECK(value.compare_exchange(expected, u32{2}, Order::AcqRel,
                                 Order::Acquire));
    CHECK(expected == u32{1});
    CHECK(value.load(Order::Acquire) == u32{2});
}

TEST_CASE("compare_exchange fails and updates expected with the observed value")
{
    Atomic<u32> value{u32{3}};
    u32 expected{1};
    CHECK(!value.compare_exchange(expected, u32{2}, Order::AcqRel,
                                  Order::Acquire));
    CHECK(expected == u32{3});
    CHECK(value.load(Order::Acquire) == u32{3});
}

TEST_CASE("compare_exchange works on a pointer")
{
    int target{0};
    Atomic<int*> value{nullptr};

    int* expected{nullptr};
    CHECK(value.compare_exchange(expected, &target, Order::AcqRel,
                                 Order::Acquire));
    CHECK(expected == nullptr);
    CHECK(value.load(Order::Acquire) == &target);

    CHECK(value.exchange(nullptr, Order::Relaxed) == &target);
    CHECK(value.load(Order::Relaxed) == nullptr);
}

// ---------------------------------------------------------------------------
// Runtime: fences compile and run
// ---------------------------------------------------------------------------

TEST_CASE("both fences are callable with an explicit ordering")
{
    using dreadstd::sync::atomic_signal_fence;
    using dreadstd::sync::atomic_thread_fence;
    atomic_thread_fence(Order::SeqCst);
    atomic_thread_fence(Order::Release);
    atomic_signal_fence(Order::Acquire);
    CHECK(true);
}
