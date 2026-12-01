// Tests for dreadstd::net::endpoint<I,O> -- the typed message endpoint over two
// rings.
//
// The compile-time facts are the shape: three references, so the endpoint is
// neither copyable nor movable. Everything else runs.
//
// A local peer pair shares the same two `RingBuffer` objects -- one per
// direction -- because the indices are the protocol, and holding copies would
// leave each side talking past the other. That is what makes these tests a
// loopback: nothing copies bytes between the endpoints, so a `recv` that
// returns a message proves `send` published it through the shared ring.
//
// The two traps the constructor owns are proven by fork-and-trap, because a
// violated precondition kills the process and an in-process check could only
// observe the surviving path.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/ring.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/net/credits.hpp>
#include <dreadstd/net/endpoint.hpp>

#include <type_traits>

#include "death.hpp"
#include <doctest/doctest.h>

using dreadstd::core::Array;
using dreadstd::net::Credits;
using dreadstd::net::Endpoint;
using dreadstd::net::EndpointError;
using dreadstd::core::RingBuffer;
using dreadstd::core::Span;
using dreadstd::core::u32;
using dreadstd::core::u8;

namespace
{
/// A message with two fields of its own: the endpoint copies bytes, so a struct
/// must round-trip as happily as an integer.
struct Message
{
    u32 sequence;
    u32 payload;
};

/// The two rings of a local peer pair, one per direction.
struct Link
{
    Link() noexcept
        : to_peer{Span<u8>(storage_to_peer.data(), sizeof(storage_to_peer))},
          to_host{Span<u8>(storage_to_host.data(), sizeof(storage_to_host))}
    {
    }

    Array<u8, 64>
        storage_to_peer{};  ///< declared before the rings: they wrap it
    Array<u8, 64> storage_to_host{};  ///< and the other direction
    RingBuffer to_peer;               ///< host writes, peer reads
    RingBuffer to_host;               ///< peer writes, host reads
};
}  // namespace

// ---------------------------------------------------------------------------
// Compile-time: three references, so no copies
// ---------------------------------------------------------------------------

static_assert(!std::is_copy_constructible_v<Endpoint<u32, u32>>,
              "a copied endpoint forks the rings");
static_assert(!std::is_move_constructible_v<Endpoint<u32, u32>>,
              "a moved endpoint forks the rings");
static_assert(
    !std::is_default_constructible_v<Endpoint<u32, u32>>,
    "an endpoint needs rings and credits, so it has no default state");

// ---------------------------------------------------------------------------
// Loopback: both directions, in order, as integers and as a struct
// ---------------------------------------------------------------------------

TEST_CASE("a loopback pair round-trips integers in order")
{
    Link link{};
    Credits<8> host_credits{};
    Credits<8> peer_credits{};
    Endpoint<u32, u32> host{link.to_peer, link.to_host, host_credits};
    Endpoint<u32, u32> peer{link.to_host, link.to_peer, peer_credits};

    SUBCASE("host to peer")
    {
        CHECK(host.send(0xAAAA'5555u).has_value());
        CHECK(host_credits.available() == 7);
        auto const got{peer.recv()};
        REQUIRE(got.has_value());
        CHECK(*got == 0xAAAA'5555u);
        CHECK(peer_credits.available() == 8);
    }

    SUBCASE("peer to host")
    {
        CHECK(peer.send(0x1234'5678u).has_value());
        auto const got{host.recv()};
        REQUIRE(got.has_value());
        CHECK(*got == 0x1234'5678u);
    }

    SUBCASE("several messages keep their order")
    {
        for (u32 value{0}; value < 8; ++value)
        {
            CHECK(host.send(value).has_value());
        }
        for (u32 value{0}; value < 8; ++value)
        {
            auto const got{peer.recv()};
            REQUIRE(got.has_value());
            CHECK(*got == value);
        }
        CHECK(host_credits.available() == 0);
    }
}

TEST_CASE("a struct message round-trips byte for byte")
{
    Link link{};
    Credits<4> host_credits{};
    Credits<4> peer_credits{};
    Endpoint<Message, Message> host{link.to_peer, link.to_host, host_credits};
    Endpoint<Message, Message> peer{link.to_host, link.to_peer, peer_credits};

    CHECK(
        host.send(Message{.sequence = 7, .payload = 0xDEAD'BEEFu}).has_value());
    auto const got{peer.recv()};
    REQUIRE(got.has_value());
    CHECK(got->sequence == 7);
    CHECK(got->payload == 0xDEAD'BEEFu);
}

// ---------------------------------------------------------------------------
// Credits: the only backpressure, and exhaustion loses nothing already sent
// ---------------------------------------------------------------------------

TEST_CASE("credits exhaustion refuses the send and keeps the queued messages")
{
    Link link{};
    Credits<2> host_credits{};
    Credits<2> peer_credits{};
    Endpoint<u32, u32> host{link.to_peer, link.to_host, host_credits};
    Endpoint<u32, u32> peer{link.to_host, link.to_peer, peer_credits};

    CHECK(host.send(1u).has_value());
    CHECK(host.send(2u).has_value());
    CHECK(host_credits.available() == 0);

    auto const refused{host.send(3u)};
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error() == EndpointError::NoCredits);
    CHECK(host_credits.available() == 0);

    // Neither queued message moved: the refusal wrote nothing.
    auto const first{peer.recv()};
    REQUIRE(first.has_value());
    CHECK(*first == 1u);
    auto const second{peer.recv()};
    REQUIRE(second.has_value());
    CHECK(*second == 2u);
    CHECK_FALSE(peer.recv().has_value());

    SUBCASE("a returned credit makes room for exactly one more send")
    {
        host_credits.release(1);
        CHECK(host_credits.available() == 1);
        CHECK(host.send(3u).has_value());
        CHECK_FALSE(host.send(4u).has_value());
        auto const third{peer.recv()};
        REQUIRE(third.has_value());
        CHECK(*third == 3u);
    }
}

TEST_CASE("a pump loop loses no message as credits recycle")
{
    Link link{};
    Credits<4> host_credits{};
    Credits<4> peer_credits{};
    Endpoint<u32, u32> host{link.to_peer, link.to_host, host_credits};
    Endpoint<u32, u32> peer{link.to_host, link.to_peer, peer_credits};

    u32 expected{0};
    for (u32 value{0}; value < 200; ++value)
    {
        // Drain first, returning each credit the transport has finished with.
        for (;;)
        {
            auto const got{peer.recv()};
            if (!got.has_value())
            {
                break;
            }
            CHECK(*got == expected);
            ++expected;
            host_credits.release(1);
        }

        REQUIRE(host.send(value).has_value());
    }

    // Drain the tail so every message is accounted for.
    for (;;)
    {
        auto const got{peer.recv()};
        if (!got.has_value())
        {
            break;
        }
        CHECK(*got == expected);
        ++expected;
        host_credits.release(1);
    }
    CHECK(expected == 200);
    CHECK(host_credits.available() == 4);
}

// ---------------------------------------------------------------------------
// A silent peer is a value, not a wait
// ---------------------------------------------------------------------------

TEST_CASE("recv on a silent peer returns Empty and consumes nothing")
{
    using dreadstd::core::usize;
    Link link{};
    Credits<4> host_credits{};
    Credits<4> peer_credits{};
    Endpoint<u32, u32> host{link.to_peer, link.to_host, host_credits};
    Endpoint<u32, u32> peer{link.to_host, link.to_peer, peer_credits};

    for (usize attempt{0}; attempt < 8; ++attempt)
    {
        auto const got{host.recv()};
        REQUIRE_FALSE(got.has_value());
        CHECK(got.error() == EndpointError::Empty);
    }

    // The peer wakes up late; nothing was consumed by the polls above.
    CHECK(peer.send(0xFEEDu).has_value());
    auto const got{host.recv()};
    REQUIRE(got.has_value());
    CHECK(*got == 0xFEEDu);
}

TEST_CASE("recv waits for a whole message and never takes a partial one")
{
    using dreadstd::core::u16;
    Link link{};
    Credits<4> host_credits{};
    Credits<4> peer_credits{};

    // The peer sends 16-bit messages into a link the host reads as 32-bit, so a
    // single send is less than one host message: the host must see nothing
    // until a second one completes the four bytes.
    Endpoint<u32, u32> host{link.to_host, link.to_peer, host_credits};
    Endpoint<u16, u16> peer{link.to_peer, link.to_host, peer_credits};

    CHECK(peer.send(u16{0x1111}).has_value());
    CHECK_FALSE(host.recv().has_value());

    CHECK(peer.send(u16{0x2222}).has_value());
    auto const got{host.recv()};
    REQUIRE(got.has_value());
    CHECK(*got == 0x2222'1111u);
}

// ---------------------------------------------------------------------------
// Constructor preconditions: the credit bound and the message size
// ---------------------------------------------------------------------------

TEST_CASE("a ring too small for one message traps")
{
    using dreadstd::core::u64;
    Array<u8, 4> inbound_storage{};
    Array<u8, 64> outbound_storage{};
    RingBuffer inbound{
        Span<u8>(inbound_storage.data(), sizeof(inbound_storage))};
    RingBuffer outbound{
        Span<u8>(outbound_storage.data(), sizeof(outbound_storage))};
    Credits<1> credit{};

    CHECK(dreadstd_test::dies_by_signal(
        [&] -> void
        {
            Endpoint<u64, u32> const bad{outbound, inbound, credit};
            (void)bad;
        }));
}

TEST_CASE("credits that do not fit the outbound ring trap")
{
    Array<u8, 64> inbound_storage{};
    Array<u8, 16> outbound_storage{};
    RingBuffer inbound{
        Span<u8>(inbound_storage.data(), sizeof(inbound_storage))};
    RingBuffer outbound{
        Span<u8>(outbound_storage.data(), sizeof(outbound_storage))};
    Credits<8> credit{};

    CHECK(dreadstd_test::dies_by_signal(
        [&] -> void
        {
            Endpoint<u32, u32> const bad{outbound, inbound, credit};
            (void)bad;
        }));
}
