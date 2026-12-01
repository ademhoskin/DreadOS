// Tests for dreadstd::sync::seqlock -- the writer-rarely, reader-fast sequence
// lock.
//
// The single-threaded cases pin the shape and the idle path: a reader with no
// writer samples once, and the writer's two increments leave the sequence
// usable. The concurrent cases are a detector, not a proof: the payload uses
// atomics so ThreadSanitizer has a protocol to check instead of the data race
// the pattern is designed around, and the real torn-read stress lives in
// tests/tsan_sync.cpp.
//
// x86-64 is TSO, so a downgraded release/acquire pair would still pass here;
// the TSAN gate is the one that fails for that mutation.

#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/sync/atomic.hpp>
#include <dreadstd/sync/seqlock.hpp>

#include <thread>
#include <type_traits>

#include <doctest/doctest.h>

using dreadstd::sync::Seqlock;
using dreadstd::core::u32;

namespace
{
using dreadstd::sync::Atomic;

/// A payload whose fields must agree. Both fields are atomic so the test itself
/// has no data race; the seqlock is what keeps the pair consistent.
struct Snapshot
{
    u32 first;   ///< the writer's version
    u32 second;  ///< the same version, written independently
};

struct Payload
{
    Atomic<u32> first{};
    Atomic<u32> second{};
};

/// Reads both fields. The seqlock calls this again if the sequence moved.
auto sample(Payload& payload) noexcept -> Snapshot
{
    return Snapshot{.first  = payload.first.load_acquire(),
                    .second = payload.second.load_acquire()};
}

/// A sampler that is not `noexcept`; `read` must refuse it.
struct ThrowingSampler
{
    auto operator()() -> Snapshot
    {
        return Snapshot{.first = 0, .second = 0};
    }
};

template<typename F>
concept Readable = requires(Seqlock const& lock, F&& sampler) {
    lock.read(static_cast<F&&>(sampler));
};

static_assert(!std::is_copy_constructible_v<Seqlock>,
              "a copied sequence orders nothing");
static_assert(!std::is_copy_assignable_v<Seqlock>, "same, on assignment");
static_assert(std::is_default_constructible_v<Seqlock>,
              "an idle sequence needs no argument");
static_assert(std::is_trivially_destructible_v<Seqlock>,
              "a sequence owns nothing to release");
static_assert(!Readable<ThrowingSampler>,
              "the sampler runs from a retry loop and must not throw");
}  // namespace

TEST_CASE("a read with no writer samples once and returns the value")
{
    using dreadstd::core::usize;

    Payload payload{};
    payload.first.store_release(7);
    payload.second.store_release(7);

    Seqlock lock{};
    usize calls{0};
    Snapshot const value{lock.read(
        [&payload, &calls]() noexcept -> Snapshot
        {
            ++calls;
            return sample(payload);
        })};

    CHECK(calls == 1);
    CHECK(value.first == 7);
    CHECK(value.second == 7);
}

TEST_CASE("the writer's pair of increments leaves the sequence usable")
{
    Payload payload{};
    Seqlock lock{};

    lock.begin_write();
    payload.first.store_release(11);
    payload.second.store_release(11);
    lock.end_write();

    Snapshot const value{lock.read([&payload]() noexcept -> Snapshot
                                   { return sample(payload); })};
    CHECK(value.first == 11);
    CHECK(value.second == 11);

    // A second write must not confuse the reader either: the sequence is even
    // again after the second `end_write`.
    lock.begin_write();
    payload.first.store_release(12);
    payload.second.store_release(12);
    lock.end_write();

    Snapshot const next{lock.read([&payload]() noexcept -> Snapshot
                                  { return sample(payload); })};
    CHECK(next.first == 12);
    CHECK(next.second == 12);
}

TEST_CASE("a concurrent reader never accepts a mismatched pair")
{
    Payload payload{};
    Seqlock lock{};
    payload.first.store_release(0);
    payload.second.store_release(0);

    constexpr u32 UPDATES{20'000};

    std::thread writer(
        [&payload, &lock]() -> void
        {
            for (u32 version{1}; version <= UPDATES; ++version)
            {
                lock.begin_write();
                payload.first.store_release(version);
                payload.second.store_release(version);
                lock.end_write();
            }
        });

    // Read until the writer has finished, checking every accepted snapshot. A
    // broken protocol shows up as first != second, which is the torn read.
    u32 observed{0};
    while (observed < UPDATES)
    {
        Snapshot const value{lock.read([&payload]() noexcept -> Snapshot
                                       { return sample(payload); })};
        REQUIRE(value.first == value.second);
        observed = value.first;
    }
    writer.join();

    CHECK(observed == UPDATES);
}
