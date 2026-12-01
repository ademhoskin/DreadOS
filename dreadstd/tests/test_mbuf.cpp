// Tests for dreadstd::net::mbuf -- the single-owner packet header over caller
// storage.
//
// Written from the header's contract. The headroom arithmetic is the
// interesting part: push_front may refuse but must never move the packet when
// it does, and pop_front may not run the length or the headroom under. The trap
// paths use the fork helper because a violated precondition kills the process.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/flags.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/net/mbuf.hpp>

#include <type_traits>

#include "death.hpp"
#include <doctest/doctest.h>

using dreadstd::core::Array;
using dreadstd::net::Mbuf;
using dreadstd::net::MbufError;
using dreadstd::core::Span;
using dreadstd::core::u8;
using dreadstd::core::usize;

namespace
{
/// Prepends `count` bytes to `segment`, each one `base + index`.
auto prepend(Mbuf& segment, u8 base, usize count) -> void
{
    auto bytes{segment.push_front(count)};
    REQUIRE(bytes.has_value());
    for (usize index{0}; index < count; ++index)
    {
        (*bytes)[index] = static_cast<u8>(base + index);
    }
}
}  // namespace

// ---------------------------------------------------------------------------
// Compile-time: the header is a value, not an owner
// ---------------------------------------------------------------------------

static_assert(std::is_trivially_copyable_v<Mbuf>,
              "the header is copied as bytes; the pool owns the storage");
static_assert(std::is_default_constructible_v<Mbuf>,
              "which is what a Result payload needs");
static_assert(std::is_same_v<decltype(Mbuf{}.data()), u8*>);
static_assert(std::is_same_v<
              decltype(static_cast<Mbuf const*>(nullptr)->data()), u8 const*>);

// ---------------------------------------------------------------------------
// Headroom: push_front grows the packet forward, pop_front gives it back
// ---------------------------------------------------------------------------

TEST_CASE("headroom arithmetic neither underflows nor moves a refused packet")
{
    Array<u8, 64> storage{};
    Mbuf packet{
        Span<u8>{storage.data(), storage.size()},
        16
    };

    CHECK(packet.data() == storage.data() + 16);
    CHECK(packet.len() == 0);
    CHECK(packet.cap() == 64);
    CHECK(packet.headroom() == 16);

    auto prepended{packet.push_front(4)};
    REQUIRE(prepended.has_value());
    CHECK(prepended->size() == 4);
    CHECK(prepended->data() == storage.data() + 12);
    CHECK(packet.data() == storage.data() + 12);
    CHECK(packet.len() == 4);
    CHECK(packet.headroom() == 12);

    auto refused{packet.push_front(13)};
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error() == MbufError::NoHeadroom);

    // A refusal is a no-op, not a partial move.
    CHECK(packet.data() == storage.data() + 12);
    CHECK(packet.len() == 4);
    CHECK(packet.headroom() == 12);

    packet.pop_front(4);
    CHECK(packet.data() == storage.data() + 16);
    CHECK(packet.len() == 0);
    CHECK(packet.headroom() == 16);

    // Exactly the whole headroom succeeds; one more byte is refused.
    auto whole{packet.push_front(16)};
    REQUIRE(whole.has_value());
    CHECK(whole->data() == storage.data());
    CHECK(packet.data() == storage.data());
    CHECK(packet.len() == 16);
    CHECK(packet.headroom() == 0);
    CHECK_FALSE(packet.push_front(1).has_value());

    packet.pop_front(16);
    CHECK(packet.data() == storage.data() + 16);
    CHECK(packet.len() == 0);
    CHECK(packet.headroom() == 16);
}

TEST_CASE("checked_mbuf reports a length that does not fit its storage")
{
    using dreadstd::net::checked_mbuf;
    Array<u8, 64> storage{};

    auto exact{checked_mbuf(Span<u8>{storage.data(), storage.size()}, 16, 48)};
    REQUIRE(exact.has_value());
    CHECK(exact->data() == storage.data() + 16);
    CHECK(exact->len() == 48);
    CHECK(exact->cap() == 64);
    CHECK(exact->headroom() == 16);

    auto too_long{
        checked_mbuf(Span<u8>{storage.data(), storage.size()}, 16, 49)};
    REQUIRE_FALSE(too_long.has_value());
    CHECK(too_long.error() == MbufError::NoSpace);

    auto too_much_headroom{
        checked_mbuf(Span<u8>{storage.data(), storage.size()}, 65, 0)};
    REQUIRE_FALSE(too_much_headroom.has_value());
    CHECK(too_much_headroom.error() == MbufError::NoSpace);
}

TEST_CASE("an empty header has no storage")
{
    Mbuf const empty{};

    CHECK(empty.data() == nullptr);
    CHECK(empty.len() == 0);
    CHECK(empty.cap() == 0);
    CHECK(empty.headroom() == 0);
    CHECK(empty.flags().none());
    CHECK(empty.next() == nullptr);
}

// ---------------------------------------------------------------------------
// Jumbo: a chain is walked in order, one segment at a time
// ---------------------------------------------------------------------------

TEST_CASE("a chained jumbo packet walks its segments in order")
{
    Array<u8, 64> first_storage{};
    Array<u8, 64> second_storage{};
    Array<u8, 64> third_storage{};
    Mbuf first{
        Span<u8>{first_storage.data(), first_storage.size()},
        64
    };
    Mbuf second{
        Span<u8>{second_storage.data(), second_storage.size()},
        64
    };
    Mbuf third{
        Span<u8>{third_storage.data(), third_storage.size()},
        64
    };

    prepend(first, u8{0x10}, 3);
    prepend(second, u8{0x20}, 2);
    prepend(third, u8{0x30}, 4);

    first.set_next(&second);
    second.set_next(&third);

    Mbuf const* segment{&first};
    u8 base{0x10};
    Array<usize, 3> lengths{3, 2, 4};
    for (usize length : lengths)
    {
        REQUIRE(segment != nullptr);
        CHECK(segment->len() == length);
        for (usize byte{0}; byte < segment->len(); ++byte)
        {
            CHECK(segment->data()[byte] == static_cast<u8>(base + byte));
        }
        base    = static_cast<u8>(base + 0x10);
        segment = segment->next();
    }
    CHECK(segment == nullptr);
}

// ---------------------------------------------------------------------------
// Offload flags travel with the packet as one word
// ---------------------------------------------------------------------------

TEST_CASE("the offload word records and clears enumerators")
{
    using dreadstd::core::Flags;
    using dreadstd::net::Offload;
    Array<u8, 64> storage{};
    Mbuf packet{
        Span<u8>{storage.data(), storage.size()}
    };

    CHECK(packet.flags().none());

    packet.set_flags(Flags{Offload::Checksum, Offload::Tso});
    CHECK(packet.flags().contains(Offload::Checksum));
    CHECK(packet.flags().contains(Offload::Tso));
    CHECK_FALSE(packet.flags().contains(Offload::Gro));
    CHECK_FALSE(packet.flags().contains(Offload::Vlan));

    packet.set_flags(packet.flags().without(Offload::Tso));
    CHECK(packet.flags().contains(Offload::Checksum));
    CHECK_FALSE(packet.flags().contains(Offload::Tso));
}

// ---------------------------------------------------------------------------
// Trap paths: a storage smaller than its headroom, a pop past the length
// ---------------------------------------------------------------------------

TEST_CASE("a headroom larger than the storage traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<u8, 8> storage{};
            Mbuf packet{
                Span<u8>{storage.data(), storage.size()},
                9
            };
        }));
}

TEST_CASE("a length past the storage traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<u8, 8> storage{};
            Mbuf packet{
                Span<u8>{storage.data(), storage.size()},
                4, 5
            };
        }));
}

TEST_CASE("popping past the packet length traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<u8, 8> storage{};
            Mbuf packet{
                Span<u8>{storage.data(), storage.size()},
                0, 4
            };
            packet.pop_front(5);
        }));
}

TEST_CASE("popping exactly the packet length does not trap")
{
    CHECK_FALSE(dreadstd_test::dies_by_signal(
        []() -> void
        {
            Array<u8, 8> storage{};
            Mbuf packet{
                Span<u8>{storage.data(), storage.size()},
                0, 4
            };
            packet.pop_front(4);
        }));
}
