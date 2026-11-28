#pragma once

/// @file endpoint.hpp
/// @brief A typed message endpoint: two byte rings and a credit count.
///
/// `Endpoint<I,O>` is the datapath's typed interface: `send` copies an `O` into the outbound ring,
/// `recv` copies an `I` out of the inbound ring, and a `Credits<N>` bounds how many sends may be
/// outstanding. Both rings are caller-owned and held by reference, so the endpoint allocates
/// nothing, owns no storage, and a local peer pair shares the same two ring objects rather than two
/// copies of them: the indices are the protocol, and a copy would fork the datapath.
///
/// **A copy, not a serialisation.** Both peers of one endpoint share the message layout, so the
/// bytes written are the object representation and the bytes read are that representation again: no
/// byte order, padding or length is reinterpreted, and this header includes nothing from
/// `wire.hpp`. `wire` exists for the remote regime, where the peer is a different machine and the
/// layout cannot be assumed.
///
/// **At-most-once delivery (design D5).** A `send` that fails is not queued, retried or remembered:
/// the message is the caller's to keep or drop, and the endpoint has no retry queue. That is the
/// whole failure contract, and it is why `send` returns an error value instead of blocking.
///
/// **Nothing blocks.** `send` returns `EndpointError::NoCredits` when every credit is outstanding,
/// so drop-versus-wait is decided at the call site. `recv` returns `EndpointError::Empty` when no
/// complete message is queued, so a peer that died mid-flight stalls nothing: the receiver polls,
/// sees `Empty`, and continues. There is no timeout, no liveness check and no partial read — a
/// message is either entirely in the ring or not visible at all, because `send` publishes only
/// after the whole object is copied.
///
/// **Threading: one sender and one receiver.** Each ring is single-producer/single-consumer, so one
/// thread may call `send` and one, possibly different, thread `recv`; two senders or two receivers
/// break the rings' rule. The credit counter itself is safe from any number of threads.
///
/// **Panic and IRQ.** Nothing here locks, allocates or calls out of line: `send` and `recv` are a
/// credit operation plus a bounded byte copy, so either may run in IRQ context while the
/// single-sender/single-receiver rule holds.
///
/// @unc The endpoint does not check that the peer exists, is alive, or has
/// consumed anything: a dead peer means `recv` returns `Empty` for as long as the
/// caller asks and `send` eventually returns `NoCredits`, which is the value D5
/// asks for and not staleness detection. Nothing validates that the bytes in the
/// inbound ring were written by a conforming sender, so a torn or forged message
/// is copied into `I` as-is; a torn message cannot come from `send` here, only
/// from another writer of the same ring. Message padding is copied, so the
/// receiving object's padding is as indeterminate as the sender's. The
/// credit/space coupling is checked once, at construction: a caller who
/// over-releases credits, or shares one `Credits<N>` between two endpoints, can
/// make `send` push a short message, and that traps on the credits' invariant
/// rather than returning an error. Nothing checks that `I` is the peer's `O`.

#include <dreadstd/core/byte_cast.hpp>
#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/ring.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/net/credits.hpp>

namespace dreadstd::net
{
using dreadstd::core::Result;
using dreadstd::core::RingBuffer;
using dreadstd::core::TriviallyStorable;
using dreadstd::core::Unit;
using dreadstd::core::as_byte_span;
using dreadstd::core::as_const_byte_span;
using dreadstd::core::contract_violation;
using dreadstd::core::u8;
using dreadstd::core::usize;
using dreadstd::net::detail::CreditCounter;
/// Why an endpoint operation moved no message.
enum class EndpointError : u8
{
    NoCredits,  ///< `send` only: every credit is outstanding, so nothing was written
    Empty       ///< `recv` only: no complete message is queued
};

/// A typed message endpoint over two caller-owned byte rings and one credit count.
///
/// @tparam I the inbound message type, read by `recv`
/// @tparam O the outbound message type, written by `send`
///
/// @note Not copyable and not movable: it holds two rings whose indices are the
/// peers' shared state, so a copy would fork the datapath. A move would not,
/// but the rings are not movable either, and one spelling of "this endpoint is
/// the pair's" is enough.
template<TriviallyStorable I, TriviallyStorable O> class Endpoint
{
public:
    /// Wraps the outbound ring, the inbound ring and the send credits.
    ///
    /// @tparam N the credit count of `credit`
    /// @param outbound the ring `send` writes into; large enough for all `N`
    /// messages at once
    /// @param inbound the ring `recv` reads from; large enough for one message
    /// @param credit the counter `send` acquires from, and the only backpressure
    /// @pre `outbound.capacity() / sizeof(O) >= N` and
    /// `inbound.capacity() >= sizeof(I)`; the rings themselves require a nonzero
    /// power-of-two capacity
    /// @note A violated precondition traps. The credit bound is what makes
    /// `send` unable to fail for want of space: with at most `N` messages
    /// outstanding and room for `N`, a held credit always fits. Checking it here
    /// rather than per send is why `send` has one error and not two.
    template<usize N>
    Endpoint(RingBuffer& outbound, RingBuffer& inbound, Credits<N>& credit) noexcept
        : m_outbound(outbound), m_inbound(inbound), m_credits(credit)
    {
        if (inbound.capacity() < sizeof(I) || outbound.capacity() / sizeof(O) < N)
        {
            contract_violation();
        }
    }

    Endpoint(Endpoint const&)                    = delete;
    auto operator=(Endpoint const&) -> Endpoint& = delete;

    /// Copies `message` into the outbound ring and returns.
    ///
    /// @param message the message to send
    /// @return success, or `EndpointError::NoCredits` with nothing written
    /// @note Never blocks and never partially publishes: either the whole object
    /// reaches the ring or the ring is untouched. A dropped message is gone; see
    /// the file comment for why that is the design.
    [[nodiscard]] auto send(O message) noexcept -> Result<Unit, EndpointError>
    {
        if (!m_credits.try_acquire(1))
        {
            return Result<Unit, EndpointError>::err(EndpointError::NoCredits);
        }

        // `as_const_byte_span` is the object representation, so this is a copy of
        // the bytes `recv` reads back, and the credit above is what guarantees
        // the room. A short push means a credit was handed out for space that
        // does not exist, which is the misconfiguration the constructor checks
        // for on the capacity it can see.
        usize const copied = m_outbound.push(as_const_byte_span(message));
        if (copied != sizeof(O))
        {
            contract_violation();
        }
        return Unit{};
    }

    /// Copies one complete message out of the inbound ring.
    ///
    /// @return the message, or `EndpointError::Empty` with nothing consumed
    /// @note Consumes nothing unless a whole `I` is queued, so a caller that
    /// polls a slow peer never observes half a message. A dead peer leaves the
    /// call returning `Empty`, which is a value: nothing waits.
    [[nodiscard]] auto recv() noexcept -> Result<I, EndpointError>
    {
        if (m_inbound.readable() < sizeof(I))
        {
            return Result<I, EndpointError>::err(EndpointError::Empty);
        }

        I message{};
        usize const copied = m_inbound.pop(as_byte_span(message));
        if (copied != sizeof(I))
        {
            contract_violation();
        }
        return message;
    }

private:
    RingBuffer& m_outbound;            ///< where `send` writes; one producer
    RingBuffer& m_inbound;             ///< where `recv` reads; one consumer
    detail::CreditCounter& m_credits;  ///< the send credits; not owned
};
}  // namespace dreadstd::net
