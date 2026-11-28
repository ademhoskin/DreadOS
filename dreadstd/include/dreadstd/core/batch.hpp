#pragma once

/// @file batch.hpp
/// @brief An N-frame cursor over a `RingBuffer`, so a burst costs one publish.
///
/// A `Batch<N>` is the producer's cursor over a `RingBuffer`: `next(n)` hands out the next
/// contiguous run of free storage, up to `n` bytes, and `commit(k)` stages the `k` bytes written
/// into it. The staged bytes are published with one `RingBuffer::commit` when the burst holds `N`
/// frames, or when `flush` is called for a shorter burst. One publish is one release store to the
/// write index, which is the write a device doorbell follows -- so a burst of up to `N` frames
/// costs one doorbell instead of one per frame.
///
/// **It owns nothing.** The cursor holds a pointer to the ring and a view of the run it has
/// borrowed; the bytes stay in the ring's own storage, and nothing allocates.
///
/// **A burst lives in one contiguous run when it can.** `next` borrows a run only when the previous
/// one is exhausted, and stages every commit into it, so the common case -- `N` frames that fit
/// before the wrap -- is one publish. A burst that reaches the end of the ring must publish what it
/// has staged before it can borrow the run after the wrap, so it costs two publishes. That is a
/// property of the ring, not a choice here.
///
/// **Threading.** Producer side only, under the ring's single-producer rule: one thread at a time.
/// `flush` is where the ring's release store happens; the consumer sees a whole burst or none of
/// it, never a staged prefix.
///
/// @unc A cursor dropped without `flush` while a
/// partial burst is staged: the bytes stay unpublished, the ring still counts their
/// space as free, and a later producer may overwrite them -- nothing reports the
/// loss. A `commit` whose `k` exceeds the view `next` last returned traps, but a
/// writer that writes past the returned `Span` before committing is not detected;
/// the run is large enough that the write lands in the ring, and staging publishes
/// whatever the caller committed. A burst is a frame count, not a byte count: the
/// cursor never checks that the frames are of one protocol or that their lengths
/// are legal. And no device doorbell is rung here -- this is the publish the caller
/// rings it after.

#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/ring.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
/// A producer cursor that stages up to `N` frames and publishes them together.
///
/// @tparam N the number of frames in a burst; at least 1
///
/// @invariant `m_used <= m_run.size()`, `m_offered <= m_run.size() - m_used`,
/// `m_frames < N` whenever control returns to the caller, and `m_used` is the
/// number of bytes staged since the last flush.
///
/// @note Non-copyable: two cursors over one ring would be two producers, which
/// is the rule the ring cannot check.
template<usize N> class Batch
{
    static_assert(N > 0, "a zero-frame burst could never publish");

public:
    /// Starts a cursor over the producer side of `ring`.
    ///
    /// @param ring the ring this cursor writes; it must outlive the cursor
    /// @pre the caller is the ring's one producer
    explicit Batch(RingBuffer& ring) noexcept : m_ring(&ring)
    {
    }

    Batch(Batch const&)                    = delete;
    auto operator=(Batch const&) -> Batch& = delete;

    /// Borrows the next contiguous run of free storage, up to `limit` bytes.
    ///
    /// The run is the rest of the current borrow when there is any, otherwise a
    /// fresh borrow from the ring. It stops at the wrap, so it may be shorter
    /// than `limit`; write at most its length and then call `commit` with what
    /// was written.
    ///
    /// @param limit the largest run to offer, in bytes
    /// @return a writable view, `0` bytes long when the ring has no free space
    /// @post `commit(k)` accepts `k <=` the returned size until the next `next`
    /// @note A limit of `0` returns an empty view without borrowing, which is
    /// how a caller skips a frame without moving the cursor.
    [[nodiscard]] auto next(usize limit) noexcept -> Span<u8>
    {
        if (limit == 0)
        {
            m_offered = 0;
            return Span<u8>{};
        }
        if (m_used == m_run.size())
        {
            // The staged bytes must be published before the run after the wrap
            // can be borrowed; this is the second publish of a wrapping burst.
            (void)flush();
            m_run = m_ring->writable_span();
        }
        usize const available = m_run.size() - m_used;
        usize const count     = limit < available ? limit : available;
        m_offered             = count;
        return m_run.subspan(m_used, count);
    }

    /// Stages the first `count` bytes of the view the last `next` returned.
    ///
    /// The bytes are published to the consumer when this is the `N`th frame of
    /// the burst, or at the next `flush` for a shorter one. Until then the
    /// consumer sees none of them.
    ///
    /// @param count the number of bytes written into the returned view
    /// @pre `count <=` the size of the view the last `next` returned
    /// @post `pending()` has grown by `count`, or the burst was published
    /// @note A violated precondition traps: publishing bytes the caller was
    /// never handed is a writer bug, not an input error. The bound is checked
    /// here because it is one compare per frame and a commit that overran would
    /// publish unrelated bytes.
    auto commit(usize count) noexcept -> void
    {
        if (count > m_offered)
        {
            contract_violation();
        }
        m_used    += count;
        m_offered -= count;
        ++m_frames;
        if (m_frames == N)
        {
            (void)flush();
        }
    }

    /// Publishes the staged bytes as one `RingBuffer::commit`.
    ///
    /// This is the doorbell for a burst that holds fewer than `N` frames: call
    /// it after the last `commit` of a poll. It is also what a full burst calls
    /// internally, so calling it again is a no-op.
    ///
    /// @return the number of bytes published, `0` when nothing was staged
    /// @post `pending()` and `frames()` are `0`
    [[nodiscard]] auto flush() noexcept -> usize
    {
        usize const published = m_used;
        if (published != 0)
        {
            m_ring->commit(published);
        }
        m_run     = Span<u8>{};
        m_used    = 0;
        m_offered = 0;
        m_frames  = 0;
        return published;
    }

    /// @return the number of bytes staged since the last flush
    [[nodiscard]] auto pending() const noexcept -> usize
    {
        return m_used;
    }

    /// @return the number of frames committed since the last flush; always
    /// below `N`, because the `N`th frame publishes and resets the burst
    [[nodiscard]] auto frames() const noexcept -> usize
    {
        return m_frames;
    }

private:
    RingBuffer* m_ring;  ///< the ring this cursor writes; not owned
    Span<u8> m_run{};    ///< the borrow staged bytes go into; empty when none
    usize m_used{};      ///< bytes of `m_run` staged since the last flush
    usize m_offered{};   ///< bytes the last `next` returned, not yet committed
    usize m_frames{};    ///< frames committed since the last flush; below `N`
};
}  // namespace dreadstd::core
