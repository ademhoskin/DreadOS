// ThreadSanitizer litmus for dreadstd::sync::seqlock and dreadstd::sync::once.
//
// A doctest run cannot see a downgraded ordering on x86-64: TSO makes Relaxed
// and Acquire/Release the same instructions, and the bytes arrive either way.
// TSAN tracks happens-before instead, so a missing edge in the once state
// machine or the seqlock handoff is reportable here.
//
// The seqlock payload is atomic so the test exercises the protocol rather than
// the data race the pattern is designed around: the two fields must always
// carry the same version, and a protocol that publishes too early accepts a
// mismatched pair. The once case is the exactly-one execution test, with an
// atomic counter because the counter is the result, not the thing under test.
//
// Standalone: its own main, no doctest.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/sync/atomic.hpp>
#include <dreadstd/sync/once.hpp>
#include <dreadstd/sync/seqlock.hpp>

#include <cstdio>
#include <thread>

namespace
{
using dreadstd::sync::Atomic;
using dreadstd::core::u32;
using dreadstd::core::usize;

constexpr u32 UPDATES{200'000};
constexpr usize THREAD_COUNT{8};

struct Payload
{
    Atomic<u32> first{};
    Atomic<u32> second{};
};

auto sample(Payload& payload) noexcept -> u32
{
    u32 const first{payload.first.load_acquire()};
    u32 const second{payload.second.load_acquire()};
    if (first != second)
    {
        return 0xFFFF'FFFFu;
    }
    return first;
}

auto seqlock_case() -> bool
{
    using dreadstd::sync::Seqlock;

    Seqlock lock{};
    Payload payload{};
    payload.first.store_release(0);
    payload.second.store_release(0);

    Atomic<bool> writer_done{};

    std::thread reader(
        [&lock, &payload, &writer_done]() -> void
        {
            for (;;)
            {
                u32 const value{lock.read([&payload]() noexcept -> u32
                                          { return sample(payload); })};
                if (value == 0xFFFF'FFFFu)
                {
                    std::fprintf(stderr,
                                 "seqlock: accepted a mismatched pair\n");
                    return;
                }
                if (value == UPDATES && writer_done.load_acquire())
                {
                    return;
                }
            }
        });

    std::thread writer(
        [&lock, &payload, &writer_done]() -> void
        {
            for (u32 version{1}; version <= UPDATES; ++version)
            {
                lock.begin_write();
                payload.first.store_release(version);
                payload.second.store_release(version);
                lock.end_write();
            }
            writer_done.store_release(true);
        });

    writer.join();
    reader.join();
    return payload.first.load_acquire() == UPDATES;
}

auto once_case() -> bool
{
    using dreadstd::core::Array;
    using dreadstd::sync::Once;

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

    if (runs.load_acquire() != 1)
    {
        std::fprintf(stderr, "once: ran %u times, expected 1\n",
                     runs.load_acquire());
        return false;
    }
    return flag.is_done();
}
}  // namespace

auto main() -> int
{
    if (!seqlock_case())
    {
        std::fprintf(stderr, "seqlock case failed\n");
        return 1;
    }
    if (!once_case())
    {
        std::fprintf(stderr, "once case failed\n");
        return 1;
    }
    return 0;
}
