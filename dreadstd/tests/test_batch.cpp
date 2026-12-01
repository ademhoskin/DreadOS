// Tests for dreadstd::core::batch -- the N-frame cursor over a RingBuffer.
//
// Written from the header's contract: a burst is staged and published once, the
// bytes a commit publishes are exactly the bytes it was handed, and a burst
// that is not full is invisible to the consumer until it is flushed. The trap
// paths use the fork helper because "the process dies" cannot be asserted
// in-process.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/batch.hpp>
#include <dreadstd/core/ring.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

#include <type_traits>

#include "death.hpp"
#include <doctest/doctest.h>

using dreadstd::core::Array;
using dreadstd::core::Batch;
using dreadstd::core::RingBuffer;
using dreadstd::core::Span;
using dreadstd::core::u8;
using dreadstd::core::usize;

// ---------------------------------------------------------------------------
// Compile-time: a cursor is one producer, so it cannot be copied
// ---------------------------------------------------------------------------

static_assert(!std::is_copy_constructible_v<Batch<32>>,
              "copying a cursor would be a second producer over one ring");
static_assert(!std::is_copy_assignable_v<Batch<32>>);
static_assert(!std::is_default_constructible_v<Batch<32>>,
              "a cursor needs the ring it writes, so it has no empty state");

// ---------------------------------------------------------------------------
// A full burst publishes once, and only what was committed
// ---------------------------------------------------------------------------

TEST_CASE("the Nth frame of a burst publishes the whole burst")
{
    Array<u8, 64> storage{};
    RingBuffer ring{
        Span<u8>{storage.data(), storage.size()}
    };
    Batch<4> tx{ring};

    u8 value{0};
    for (usize frame{0}; frame < 4; ++frame)
    {
        Span<u8> run{tx.next(4)};
        REQUIRE(run.size() == 4);
        for (u8& byte : run)
        {
            byte = value++;
        }
        tx.commit(4);

        if (frame + 1 < 4)
        {
            CHECK(ring.readable() == 0);
            CHECK(tx.pending() == 4 * (frame + 1));
            CHECK(tx.frames() == frame + 1);
        }
    }

    CHECK(ring.readable() == 16);
    CHECK(tx.pending() == 0);
    CHECK(tx.frames() == 0);

    Array<u8, 16> output{};
    CHECK(ring.pop(Span<u8>{output.data(), output.size()}) == 16);
    for (usize index{0}; index < 16; ++index)
    {
        CHECK(output[index] == static_cast<u8>(index));
    }
}

TEST_CASE("a partial burst is invisible until it is flushed")
{
    Array<u8, 64> storage{};
    RingBuffer ring{
        Span<u8>{storage.data(), storage.size()}
    };
    Batch<4> tx{ring};

    for (usize frame{0}; frame < 2; ++frame)
    {
        Span<u8> run{tx.next(4)};
        REQUIRE(run.size() == 4);
        for (u8& byte : run)
        {
            byte = static_cast<u8>(frame);
        }
        tx.commit(4);
    }

    CHECK(tx.frames() == 2);
    CHECK(tx.pending() == 8);
    CHECK(ring.readable() == 0);

    CHECK(tx.flush() == 8);
    CHECK(ring.readable() == 8);
    CHECK(tx.pending() == 0);
    CHECK(tx.frames() == 0);
    CHECK(tx.flush() == 0);
    CHECK(ring.readable() == 8);
}

TEST_CASE("commit publishes exactly k, not the n it was asked for")
{
    Array<u8, 64> storage{};
    RingBuffer ring{
        Span<u8>{storage.data(), storage.size()}
    };
    Batch<2> tx{ring};

    Span<u8> first{tx.next(16)};
    REQUIRE(first.size() == 16);
    for (usize index{0}; index < 3; ++index)
    {
        first[index] = static_cast<u8>(index);
    }
    tx.commit(3);

    Span<u8> second{tx.next(16)};
    REQUIRE(second.size() == 16);
    CHECK(&second[0] == &first[3]);
    for (usize index{0}; index < 5; ++index)
    {
        second[index] = static_cast<u8>(3 + index);
    }
    tx.commit(5);

    CHECK(ring.readable() == 8);

    Array<u8, 8> output{};
    CHECK(ring.pop(Span<u8>{output.data(), output.size()}) == 8);
    for (usize index{0}; index < 8; ++index)
    {
        CHECK(output[index] == static_cast<u8>(index));
    }
}

// ---------------------------------------------------------------------------
// The run is bounded by the limit, then by the ring's wrap
// ---------------------------------------------------------------------------

TEST_CASE("next offers at most the limit, then at most the contiguous run")
{
    Array<u8, 16> storage{};
    RingBuffer ring{
        Span<u8>{storage.data(), storage.size()}
    };
    Batch<2> tx{ring};

    CHECK(tx.next(100).size() == 16);

    // Frame one fills the ring, so the next borrow has to publish it and then
    // finds nothing: the consumer has not freed any space yet.
    tx.commit(16);
    CHECK(ring.readable() == 0);
    CHECK(tx.next(100).size() == 0);
    CHECK(ring.readable() == 16);

    Span<u8> readable{ring.readable_span()};
    REQUIRE(readable.size() == 16);
    ring.release(8);

    // Head is at 16 and tail at 8: the next run wraps at the capacity.
    CHECK(tx.next(100).size() == 8);
}

// ---------------------------------------------------------------------------
// Trap paths: the cursor refuses a commit it never handed out
// ---------------------------------------------------------------------------

TEST_CASE("a commit without a preceding next traps")
{
    Array<u8, 16> storage{};
    RingBuffer ring{
        Span<u8>{storage.data(), storage.size()}
    };
    CHECK(dreadstd_test::dies_by_signal(
        [&ring]() -> void
        {
            Batch<4> tx{ring};
            tx.commit(1);
        }));
}

TEST_CASE("a commit past the view next returned traps")
{
    Array<u8, 16> storage{};
    RingBuffer ring{
        Span<u8>{storage.data(), storage.size()}
    };
    CHECK(dreadstd_test::dies_by_signal(
        [&ring]() -> void
        {
            Batch<4> tx{ring};
            (void)tx.next(4);
            tx.commit(5);
        }));
}

TEST_CASE(
    "a commit exactly the size of the view does not trap, spending it does")
{
    Array<u8, 16> storage{};
    RingBuffer ring{
        Span<u8>{storage.data(), storage.size()}
    };
    CHECK_FALSE(dreadstd_test::dies_by_signal(
        [&ring]() -> void
        {
            Batch<4> tx{ring};
            (void)tx.next(4);
            tx.commit(4);
        }));
    CHECK(dreadstd_test::dies_by_signal(
        [&ring]() -> void
        {
            Batch<4> tx{ring};
            (void)tx.next(4);
            tx.commit(4);
            tx.commit(1);
        }));
}
