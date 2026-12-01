// Tests for dreadstd::net::descriptor_ring -- the NIC descriptor ring.
//
// Written from the header's contract: a descriptor is touched once per packet,
// a burst is N acquires and one publish, and the descriptor a call hands out is
// the one the counters say. The prefetch is invisible to the language, so its
// tests assert what it must *not* do -- write, publish, or move the counters on
// its own
// -- rather than trying to observe a cache miss that no test can see.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/net/descriptor.hpp>

#include <type_traits>

#include "death.hpp"
#include <doctest/doctest.h>

using dreadstd::core::Array;
using dreadstd::net::DescriptorRing;
using dreadstd::core::Span;
using dreadstd::core::u16;
using dreadstd::core::u32;
using dreadstd::core::usize;

namespace
{
using dreadstd::core::u64;

constexpr usize LAPS{1000};

/// A descriptor shaped like a device's: an address, a length, and an id a test
/// can follow through the ring.
struct PacketDescriptor
{
    u64 buffer;  ///< where the packet's bytes are
    u32 length;  ///< the packet length
    u16 id;      ///< the order this descriptor was written in
};
}  // namespace

// ---------------------------------------------------------------------------
// Compile-time: the ring owns its counters, so it cannot be copied
// ---------------------------------------------------------------------------

static_assert(!std::is_copy_constructible_v<DescriptorRing<PacketDescriptor>>,
              "copying a ring would fork its counters");
static_assert(!std::is_copy_assignable_v<DescriptorRing<PacketDescriptor>>,
              "assigning a ring would fork its counters");
static_assert(
    !std::is_default_constructible_v<DescriptorRing<PacketDescriptor>>,
    "a ring needs storage, so it has no default state");

// ---------------------------------------------------------------------------
// Empty and full are the two boundaries
// ---------------------------------------------------------------------------

TEST_CASE("empty and full are the two boundaries")
{
    Array<PacketDescriptor, 4> storage{};
    DescriptorRing<PacketDescriptor> ring{
        Span<PacketDescriptor>{storage.data(), storage.size()}
    };

    CHECK(ring.capacity() == 4);
    CHECK(ring.empty());
    CHECK_FALSE(ring.full());
    CHECK(ring.filled() == 0);
    CHECK(ring.vacant() == 4);
    CHECK(ring.ready() == nullptr);

    for (PacketDescriptor& slot : storage)
    {
        CHECK(ring.acquire() == &slot);
    }
    // Acquired but not published: the free side is spent and the device sees
    // nothing.
    CHECK(ring.full());
    CHECK(ring.empty());
    CHECK(ring.vacant() == 0);
    CHECK(ring.acquire() == nullptr);

    ring.publish(4);
    CHECK(ring.full());
    CHECK_FALSE(ring.empty());
    CHECK(ring.filled() == 4);
    CHECK(ring.vacant() == 0);
    CHECK(ring.ready() == &storage[0]);

    ring.consume(4);
    CHECK(ring.empty());
    CHECK(ring.vacant() == 4);
}

// ---------------------------------------------------------------------------
// A burst: N acquires, one publish, one doorbell
// ---------------------------------------------------------------------------

TEST_CASE("a burst is invisible until its one publish")
{
    Array<PacketDescriptor, 8> storage{};
    DescriptorRing<PacketDescriptor> ring{
        Span<PacketDescriptor>{storage.data(), storage.size()}
    };

    for (usize index{0}; index < 3; ++index)
    {
        PacketDescriptor* descriptor{ring.acquire()};
        REQUIRE(descriptor != nullptr);
        descriptor->id     = static_cast<u16>(index);
        descriptor->length = static_cast<u32>(index) * 64;
    }
    CHECK(ring.filled() == 0);
    CHECK(ring.empty());
    CHECK(ring.ready() == nullptr);
    CHECK(ring.vacant() == 5);

    ring.publish(3);
    CHECK(ring.filled() == 3);
    CHECK(ring.vacant() == 5);

    for (usize index{0}; index < 3; ++index)
    {
        PacketDescriptor* descriptor{ring.ready()};
        REQUIRE(descriptor != nullptr);
        CHECK(descriptor->id == static_cast<u16>(index));
        CHECK(descriptor->length == static_cast<u32>(index) * 64);
        ring.consume(1);
    }
    CHECK(ring.empty());
    CHECK(ring.filled() == 0);
}

// ---------------------------------------------------------------------------
// Masking, not modulo: many laps over the wrap keep the order
// ---------------------------------------------------------------------------

TEST_CASE("many laps over the wrap preserve order")
{
    Array<PacketDescriptor, 8> storage{};
    DescriptorRing<PacketDescriptor> ring{
        Span<PacketDescriptor>{storage.data(), storage.size()}
    };

    u32 sent{0};
    u32 received{0};
    for (usize lap{0}; lap < LAPS; ++lap)
    {
        for (usize index{0}; index < ring.capacity(); ++index)
        {
            PacketDescriptor* descriptor{ring.acquire()};
            REQUIRE(descriptor != nullptr);
            descriptor->id = static_cast<u16>(sent++);
            ring.publish(1);
        }
        CHECK(ring.full());

        for (usize index{0}; index < ring.capacity(); ++index)
        {
            PacketDescriptor* descriptor{ring.ready()};
            REQUIRE(descriptor != nullptr);
            CHECK(descriptor->id == static_cast<u16>(received++));
            ring.consume(1);
        }
        CHECK(ring.empty());
    }
}

// ---------------------------------------------------------------------------
// One descriptor per call, contiguous up to the wrap, then back to slot zero
// ---------------------------------------------------------------------------

TEST_CASE("each call hands out one descriptor, contiguous up to the wrap")
{
    Array<PacketDescriptor, 8> storage{};
    DescriptorRing<PacketDescriptor> ring{
        Span<PacketDescriptor>{storage.data(), storage.size()}
    };

    // Move both counters to 3 without wrapping, so the free side starts at 3.
    for (usize index{0}; index < 3; ++index)
    {
        REQUIRE(ring.acquire() == &storage[index]);
    }
    ring.publish(3);
    ring.consume(3);
    CHECK(ring.empty());

    // The run to the end of the storage is one descriptor per call, and the
    // call after the wrap goes back to slot zero.
    for (usize index{3}; index < 8; ++index)
    {
        REQUIRE(ring.acquire() == &storage[index]);
    }
    REQUIRE(ring.acquire() == &storage[0]);
    ring.publish(6);
    CHECK(ring.filled() == 6);

    for (usize index{3}; index < 8; ++index)
    {
        REQUIRE(ring.ready() == &storage[index]);
        ring.consume(1);
    }
    REQUIRE(ring.ready() == &storage[0]);
    ring.consume(1);
    CHECK(ring.empty());
}

// ---------------------------------------------------------------------------
// The prefetch is a hint: it writes nothing, publishes nothing, and moves no
// counter on its own
// ---------------------------------------------------------------------------

TEST_CASE("a prefetch does not change observable ordering")
{
    // Eight slots, four published: the four on the free side are the ones the
    // prefetches aim at, and they must stay untouched.
    Array<PacketDescriptor, 8> storage{};
    DescriptorRing<PacketDescriptor> ring{
        Span<PacketDescriptor>{storage.data(), storage.size()}
    };
    Span<PacketDescriptor> const published{
        Span<PacketDescriptor>{storage.data(), storage.size()}
        .first(4)
    };
    Span<PacketDescriptor> const free_side{
        Span<PacketDescriptor>{storage.data(), storage.size()}
        .subspan(4, 4)
    };

    u16 next_id{0};
    for (PacketDescriptor& slot : published)
    {
        REQUIRE(ring.acquire() == &slot);
        slot.id = next_id++;
    }
    ring.publish(4);
    CHECK(ring.filled() == 4);
    CHECK(ring.vacant() == 4);

    // Reading does not publish, consume, reorder, or write: `ready` twice hands
    // out the same descriptor, and the descriptors still carry the ids they
    // went in with.
    REQUIRE(ring.ready() == &storage[0]);
    REQUIRE(ring.ready() == &storage[0]);
    REQUIRE(ring.ready() == &storage[0]);
    u16 expected{0};
    for (PacketDescriptor const& slot : published)
    {
        CHECK(slot.id == expected++);
    }

    // The prefetch of the next free slot, made by the acquire calls above and
    // by the one below, writes nothing.
    for (PacketDescriptor const& slot : free_side)
    {
        CHECK(slot.buffer == 0);
        CHECK(slot.length == 0);
        CHECK(slot.id == 0);
    }

    // And the order the device filled them in survives the prefetched reads.
    REQUIRE(ring.ready() == &published[0]);
    CHECK(published[0].id == 0);
    ring.consume(1);
    REQUIRE(ring.ready() == &published[1]);
    CHECK(published[1].id == 1);

    // A freed slot is acquired again at the head, which is the slot after the
    // staged ones, and the prefetch there writes nothing either.
    PacketDescriptor* rearmed{ring.acquire()};
    REQUIRE(rearmed == &free_side[0]);
    CHECK(rearmed->id == 0);
    CHECK(published[2].id == 2);
    CHECK(published[3].id == 3);
}

// ---------------------------------------------------------------------------
// Runtime: the extent is a nonzero power of two, checked at construction
// ---------------------------------------------------------------------------

TEST_CASE("a non-power-of-two extent traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<PacketDescriptor, 3> storage{};
            DescriptorRing<PacketDescriptor> ring{
                Span<PacketDescriptor>{storage.data(), storage.size()}
            };
        }));
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<PacketDescriptor, 5> storage{};
            DescriptorRing<PacketDescriptor> ring{
                Span<PacketDescriptor>{storage.data(), storage.size()}
            };
        }));
}

TEST_CASE("an empty extent traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<PacketDescriptor, 1> storage{};
            DescriptorRing<PacketDescriptor> ring{
                Span<PacketDescriptor>(storage.data(), usize{0})};
        }));
}

// ---------------------------------------------------------------------------
// Runtime: publish and consume trap past what was acquired or filled
// ---------------------------------------------------------------------------

TEST_CASE("publishing more than was acquired traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<PacketDescriptor, 4> storage{};
            DescriptorRing<PacketDescriptor> ring{
                Span<PacketDescriptor>{storage.data(), storage.size()}
            };
            (void)ring.acquire();
            ring.publish(2);
        }));
}

TEST_CASE("publishing a burst twice traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<PacketDescriptor, 4> storage{};
            DescriptorRing<PacketDescriptor> ring{
                Span<PacketDescriptor>{storage.data(), storage.size()}
            };
            (void)ring.acquire();
            ring.publish(1);
            ring.publish(1);
        }));
}

TEST_CASE("consuming more than was filled traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<PacketDescriptor, 4> storage{};
            DescriptorRing<PacketDescriptor> ring{
                Span<PacketDescriptor>{storage.data(), storage.size()}
            };
            ring.consume(1);
        }));
}

TEST_CASE("consuming past the filled descriptors traps with the tail advanced")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<PacketDescriptor, 4> storage{};
            DescriptorRing<PacketDescriptor> ring{
                Span<PacketDescriptor>{storage.data(), storage.size()}
            };
            (void)ring.acquire();
            ring.publish(1);
            ring.consume(1);
            ring.consume(1);
        }));
}

TEST_CASE("publish and consume exactly on the boundary do not trap")
{
    CHECK_FALSE(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<PacketDescriptor, 4> storage{};
            DescriptorRing<PacketDescriptor> ring{
                Span<PacketDescriptor>{storage.data(), storage.size()}
            };
            for (usize index{0}; index < 4; ++index)
            {
                (void)ring.acquire();
            }
            ring.publish(4);
            ring.consume(4);
        }));
}
