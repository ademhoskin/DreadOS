// Tests for dreadstd::core::RingBuffer -- the single-producer/single-consumer
// byte ring.
//
// The compile-time facts are the type's contract: the ring is neither copyable
// nor assignable, and it stores no capacity in the type. Everything else runs.
// The wraparound and borrow tests are single-threaded and deterministic; the
// last test is the only concurrent one, and its assertion is deterministic
// because the producer writes a known sequence and the consumer checks every
// byte against it, so a lost, duplicated, or reordered byte fails the check
// regardless of timing.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/ring.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

#include <atomic>
#include <thread>
#include <type_traits>

#include "death.hpp"
#include <doctest/doctest.h>

using dreadstd::core::Array;
using dreadstd::core::RingBuffer;
using dreadstd::core::detail::saturating_sub;
using dreadstd::core::Span;
using dreadstd::core::u8;
using dreadstd::core::usize;

namespace
{
constexpr usize LAPS{1000};
}  // namespace

// ---------------------------------------------------------------------------
// Compile-time: the ring owns its indices, so it cannot be copied
// ---------------------------------------------------------------------------

static_assert(!std::is_copy_constructible_v<RingBuffer>,
              "copying a ring would fork its indices");
static_assert(!std::is_copy_assignable_v<RingBuffer>,
              "assigning a ring would fork its indices");
static_assert(!std::is_default_constructible_v<RingBuffer>,
              "a ring needs storage, so it has no default state");

// ---------------------------------------------------------------------------
// Single-threaded: many laps over the wrap, one byte at a time
// ---------------------------------------------------------------------------

TEST_CASE("many laps over the wrap preserve order")
{
    Array<u8, 8> storage{};
    RingBuffer ring{
        Span<u8>{storage.data(), storage.size()}
    };

    u8 sent{0};
    u8 received{0};
    for (usize lap{0}; lap < LAPS; ++lap)
    {
        for (usize index{0}; index < ring.capacity(); ++index)
        {
            u8 const value{sent++};
            CHECK(ring.push(Span<u8 const>(&value, usize{1})) == 1);
        }
        CHECK(ring.full());
        CHECK(ring.readable() == ring.capacity());

        for (usize index{0}; index < ring.capacity(); ++index)
        {
            u8 value{0};
            CHECK(ring.pop(Span<u8>(&value, usize{1})) == 1);
            CHECK(value == received++);
        }
        CHECK(ring.empty());
    }
}

// ---------------------------------------------------------------------------
// Empty and full boundaries
// ---------------------------------------------------------------------------

TEST_CASE("empty and full are the two boundaries")
{
    Array<u8, 4> storage{};
    RingBuffer ring{
        Span<u8>{storage.data(), storage.size()}
    };

    CHECK(ring.empty());
    CHECK_FALSE(ring.full());
    CHECK(ring.readable() == 0);
    CHECK(ring.writable() == 4);
    CHECK(ring.pop(Span<u8>(storage.data(), usize{4})) == 0);

    Array<u8, 4> const input{1, 2, 3, 4};
    CHECK(ring.push(Span<u8 const>{input.data(), input.size()}) == 4);
    CHECK(ring.full());
    CHECK_FALSE(ring.empty());
    CHECK(ring.readable() == 4);
    CHECK(ring.writable() == 0);

    Array<u8, 1> const extra{5};
    CHECK(ring.push(Span<u8 const>{extra.data(), extra.size()}) == 0);

    Array<u8, 4> output{};
    CHECK(ring.pop(Span<u8>{output.data(), output.size()}) == 4);
    CHECK(output[0] == 1);
    CHECK(output[3] == 4);
    CHECK(ring.empty());
}

// ---------------------------------------------------------------------------
// Partial push and pop: the count returned is the contract
// ---------------------------------------------------------------------------

TEST_CASE("a push larger than the free space accepts only a prefix")
{
    Array<u8, 8> storage{};
    RingBuffer ring{
        Span<u8>{storage.data(), storage.size()}
    };

    Array<u8, 5> const first{0, 1, 2, 3, 4};
    Array<u8, 5> const second{5, 6, 7, 8, 9};

    CHECK(ring.push(Span<u8 const>{first.data(), first.size()}) == 5);
    CHECK(ring.push(Span<u8 const>{second.data(), second.size()}) == 3);
    CHECK(ring.readable() == 8);

    Array<u8, 4> output{};
    CHECK(ring.pop(Span<u8>{output.data(), output.size()}) == 4);
    CHECK(output[0] == 0);
    CHECK(output[3] == 3);
    CHECK(ring.readable() == 4);
    CHECK(ring.pop(Span<u8>{output.data(), output.size()}) == 4);
    CHECK(output[0] == 4);
    CHECK(output[3] == 7);
    CHECK(ring.empty());
}

// ---------------------------------------------------------------------------
// Masking, not modulo: a contiguous push and pop across the wrap
// ---------------------------------------------------------------------------

TEST_CASE("a push and a pop that cross the wrap keep their order")
{
    Array<u8, 8> storage{};
    RingBuffer ring{
        Span<u8>{storage.data(), storage.size()}
    };

    Array<u8, 6> const head_bytes{0, 1, 2, 3, 4, 5};
    CHECK(ring.push(Span<u8 const>{head_bytes.data(), head_bytes.size()}) == 6);

    Array<u8, 3> scratch{};
    CHECK(ring.pop(Span<u8>{scratch.data(), scratch.size()}) == 3);
    CHECK(scratch[0] == 0);
    CHECK(scratch[2] == 2);

    // The next write starts at slot 6 and wraps to slot 0.
    Array<u8, 5> const tail_bytes{6, 7, 8, 9, 10};
    CHECK(ring.push(Span<u8 const>{tail_bytes.data(), tail_bytes.size()}) == 5);
    CHECK(ring.readable() == 8);

    Array<u8, 8> output{};
    CHECK(ring.pop(Span<u8>{output.data(), output.size()}) == 8);
    for (usize index{0}; index < 8; ++index)
    {
        CHECK(output[index] == static_cast<u8>(3 + index));
    }
    CHECK(ring.empty());
}

// ---------------------------------------------------------------------------
// Borrow API: writable_span/commit and readable_span/release
// ---------------------------------------------------------------------------

TEST_CASE("the borrow API commits and releases a contiguous run")
{
    Array<u8, 8> storage{};
    RingBuffer ring{
        Span<u8>{storage.data(), storage.size()}
    };

    Span<u8> write{ring.writable_span()};
    CHECK(write.size() == 8);
    for (usize index{0}; index < 4; ++index)
    {
        write[index] = static_cast<u8>(index + 10);
    }
    ring.commit(4);

    CHECK(ring.readable() == 4);
    CHECK(ring.writable() == 4);

    Span<u8> read{ring.readable_span()};
    CHECK(read.size() == 4);
    for (usize index{0}; index < 4; ++index)
    {
        CHECK(read[index] == static_cast<u8>(index + 10));
    }
    ring.release(4);

    CHECK(ring.empty());
    CHECK(ring.writable() == 8);
}

TEST_CASE("the borrow API splits a run at the wrap")
{
    Array<u8, 8> storage{};
    RingBuffer ring{
        Span<u8>{storage.data(), storage.size()}
    };

    Span<u8> first{ring.writable_span()};
    CHECK(first.size() == 8);
    for (usize index{0}; index < 6; ++index)
    {
        first[index] = static_cast<u8>(index);
    }
    ring.commit(6);

    Span<u8> read{ring.readable_span()};
    CHECK(read.size() == 6);
    ring.release(4);

    // Slot 6 is free and slot 0 is free, so the next run wraps and stops at 8.
    Span<u8> tail{ring.writable_span()};
    CHECK(tail.size() == 2);
    tail[0] = 6;
    tail[1] = 7;
    ring.commit(2);

    Span<u8> after_wrap{ring.writable_span()};
    CHECK(after_wrap.size() == 4);

    Array<u8, 8> output{};
    CHECK(ring.pop(Span<u8>{output.data(), output.size()}) == 4);
    CHECK(output[0] == 4);
    CHECK(output[3] == 7);
    CHECK(ring.empty());
}

// ---------------------------------------------------------------------------
// Runtime: a non-power-of-two or empty buffer traps in the constructor
// ---------------------------------------------------------------------------

TEST_CASE("a non-power-of-two buffer traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<u8, 3> storage{};
            RingBuffer ring{
                Span<u8>{storage.data(), storage.size()}
            };
        }));
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<u8, 5> storage{};
            RingBuffer ring{
                Span<u8>{storage.data(), storage.size()}
            };
        }));
}

TEST_CASE("an empty buffer traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<u8, 1> storage{};
            RingBuffer ring{Span<u8>(storage.data(), usize{0})};
        }));
}

TEST_CASE("capacity reports the buffer size")
{
    // In the parent, not inside a forked child: a CHECK in a process that then
    // calls _Exit can never reach the parent's failure count.
    Array<u8, 8> storage{};
    RingBuffer ring{
        Span<u8>{storage.data(), storage.size()}
    };
    CHECK(ring.capacity() == 8);
}

// ---------------------------------------------------------------------------
// Runtime: commit and release trap only past the free or readable count
// ---------------------------------------------------------------------------

TEST_CASE("commit past the free space traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<u8, 4> storage{};
            RingBuffer ring{
                Span<u8>{storage.data(), storage.size()}
            };
            ring.commit(5);
        }));
}

TEST_CASE("commit past the free space traps when the ring is partly full")
{
    // Fresh-ring case above cannot tell `capacity - used` from `capacity`; this
    // can, because one byte is already published and only three are free.
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<u8, 4> storage{};
            RingBuffer ring{
                Span<u8>{storage.data(), storage.size()}
            };
            Array<u8, 1> const one{0xAB};
            if (ring.push(Span<u8 const>{one.data(), 1}) != 1)
            {
                std::_Exit(0);
            }
            ring.commit(4);
        }));
}

TEST_CASE("release past the readable count traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<u8, 4> storage{};
            RingBuffer ring{
                Span<u8>{storage.data(), storage.size()}
            };
            ring.release(1);
        }));
}

TEST_CASE("release past the readable count traps with the tail advanced")
{
    // With tail > 0 the bound is `head - tail`, not `head`; this case is the
    // one that distinguishes them.
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<u8, 4> storage{};
            RingBuffer ring{
                Span<u8>{storage.data(), storage.size()}
            };
            Array<u8, 4> const four{1, 2, 3, 4};
            Array<u8, 2> sink{};
            if (ring.push(Span<u8 const>{four.data(), 4}) != 4 ||
                ring.pop(Span<u8>{sink.data(), sink.size()}) != 2)
            {
                std::_Exit(0);
            }
            ring.release(3);
        }));
}

TEST_CASE("a full ring offers no writable span")
{
    Array<u8, 4> storage{};
    RingBuffer ring{
        Span<u8>{storage.data(), storage.size()}
    };
    Array<u8, 4> const four{1, 2, 3, 4};
    REQUIRE(ring.push(Span<u8 const>{four.data(), 4}) == 4);
    CHECK(ring.full());
    CHECK(ring.writable_span().empty());
}

TEST_CASE("an empty ring offers no readable span")
{
    Array<u8, 4> storage{};
    RingBuffer ring{
        Span<u8>{storage.data(), storage.size()}
    };
    CHECK(ring.empty());
    CHECK(ring.readable_span().empty());
}

TEST_CASE("commit and release exactly on the boundary do not trap")
{
    CHECK_FALSE(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<u8, 4> storage{};
            RingBuffer ring{
                Span<u8>{storage.data(), storage.size()}
            };
            ring.commit(4);
            ring.release(4);
        }));
}

// ---------------------------------------------------------------------------
// The saturating clamp: no single-threaded case can produce a stale snapshot,
// so the helper is pinned directly rather than through the ring.
// ---------------------------------------------------------------------------

static_assert(saturating_sub(3, 5) == 0, "a stale snapshot reports empty");
static_assert(saturating_sub(5, 3) == 2, "the ordinary case subtracts");
static_assert(saturating_sub(0, 0) == 0, "zero minus zero");

// ---------------------------------------------------------------------------
// Two threads: every byte arrives, in order, exactly once
// ---------------------------------------------------------------------------

TEST_CASE("a producer and a consumer move every byte intact and in order")
{
    constexpr usize capacity{256};
    constexpr usize total{usize{1}
                          << usize{20}};  // many laps over a small ring
    constexpr usize chunk_size{37};
    constexpr usize spin_limit{usize{1} << usize{30}};

    Array<u8, capacity> storage{};
    RingBuffer ring{
        Span<u8>{storage.data(), storage.size()}
    };
    std::atomic<bool> failed{false};

    std::thread consumer(
        [&]() -> void
        {
            usize consumed{0};
            usize idle{0};
            while (consumed < total)
            {
                Span<u8> view{ring.readable_span()};
                usize const size{view.size()};
                for (usize index{0}; index < size; ++index)
                {
                    u8 const want{static_cast<u8>((consumed + index) & 0xFFu)};
                    if (view[index] != want)
                    {
                        failed.store(true, std::memory_order_relaxed);
                    }
                }
                if (size == 0)
                {
                    if (++idle > spin_limit)
                    {
                        failed.store(true, std::memory_order_relaxed);
                        return;
                    }
                    continue;
                }
                idle = 0;
                ring.release(size);
                consumed += size;
            }
        });

    std::thread producer(
        [&]() -> void
        {
            usize sent{0};
            usize idle{0};
            while (sent < total)
            {
                usize const remaining{total - sent};
                usize const want{remaining < chunk_size ? remaining
                                                        : chunk_size};
                Span<u8> view{ring.writable_span()};
                usize const count{view.size() < want ? view.size() : want};
                for (usize index{0}; index < count; ++index)
                {
                    view[index] = static_cast<u8>((sent + index) & 0xFFu);
                }
                if (count == 0)
                {
                    if (++idle > spin_limit)
                    {
                        failed.store(true, std::memory_order_relaxed);
                        return;
                    }
                    continue;
                }
                idle = 0;
                ring.commit(count);
                sent += count;
            }
        });

    producer.join();
    consumer.join();

    CHECK_FALSE(failed.load(std::memory_order_relaxed));
    CHECK(ring.empty());
}
