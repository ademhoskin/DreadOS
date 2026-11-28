#pragma once

/// @file seqlock.hpp
/// @brief A reader-fast, writer-rarely sequence lock over one counter.
///
/// `Seqlock` publishes a value without making readers take a lock. One writer increments the
/// sequence to an odd value with a release operation, updates the protected data, then increments
/// again to an even value with another release. A reader samples the sequence, reads the data,
/// fences, and samples the sequence again: a changed or odd value means it retried, so the value it
/// accepts was never observed while the writer was mid-update.
///
/// **Threading model: one writer, many readers.** Two writers would each break the other's odd/even
/// protocol, so the writer side is the caller's exclusivity; readers are concurrent with one
/// another and with the writer. The data itself is not this type's: `read` takes a callable that
/// samples it, and the caller decides what a consistent snapshot is.
///
/// **Ordering:** both writer increments are release operations, and both reader samples are
/// acquire-ordered -- the first by an acquire load, the second by an acquire fence followed by a
/// relaxed load. The release on the second increment publishes the data writes; the reader's fence
/// keeps its data loads from moving past the final sequence sample, so a stable even sequence means
/// every sampled byte belongs to that version.
///
/// **Context:** no allocation, no lock and no call except the caller's sampler, so a writer is safe
/// in interrupt context as far as this type is concerned. A reader retries while the writer is
/// active, so it must not be the only way to make progress on a core whose writer it interrupted.
///
/// @unc The abstract machine, not the algorithm: the protected data is written
/// by the writer and read by readers without an atomic operation or a lock, so
/// C++ calls that a data race even when the sequence says the bytes are
/// consistent. The pattern is correct for the compiler and target this library
/// builds for only when the caller's sampler reads the data as a value the
/// target can tear and detect -- a plain struct of machine words -- and the
/// `tests/tsan_sync.cpp` stress case therefore uses atomics in the payload so
/// ThreadSanitizer is checking the protocol rather than reporting the race the
/// protocol is designed around. A reader that is preempted mid-sample can starve
/// while the writer runs, and nothing bounds the retry count. Two writers, a
/// writer that faults between `begin_write` and `end_write`, or a caller that
/// lets the sequence counter wrap past an odd value are not detected. A reader
/// callback that has side effects has them once per attempt, not once per
/// `read`, and no `read` is guaranteed to be the last one after a write finishes
/// -- only that every accepted value is internally consistent.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/sync/atomic.hpp>

namespace dreadstd::sync
{
using dreadstd::core::detail::remove_cv_t;
using dreadstd::core::detail::remove_reference_t;
using dreadstd::core::usize;
/// A sequence counter a reader can validate against a writer.
///
/// The sequence is one unsigned word: even means no write is in progress, odd
/// means one is, and a different value at the end of a read means the reader
/// overlapped an update and must retry. The counter is the whole object; the
/// data it protects is the caller's.
///
/// @note Non-copyable and non-movable: a copy would have its own sequence and
/// stop ordering the original's data. A namespace-scope `Seqlock` needs no
/// initializer.
class Seqlock
{
public:
    /// A lock with an even, zero sequence.
    constexpr Seqlock() noexcept = default;

    /// Deleted: two sequences over one datum would not agree on whether a write
    /// is in progress.
    Seqlock(Seqlock const&) = delete;

    /// Deleted: see the copy constructor.
    auto operator=(Seqlock const&) -> Seqlock& = delete;

    /// Marks the start of a write, publishing it with release ordering.
    ///
    /// @pre the calling thread is the only writer
    /// @post the sequence is odd and every reader that samples it from now on
    /// retries
    /// @note Every `begin_write` needs exactly one `end_write`. A writer that
    /// branches out without ending leaves the sequence odd and every reader
    /// spinning, which is the failure the pairing exists to avoid.
    auto begin_write() noexcept -> void
    {
        (void)m_sequence.fetch_add(1, Order::Release);
    }

    /// Marks the end of a write, publishing the data with release ordering.
    ///
    /// @pre the calling thread called `begin_write` and has finished writing
    /// @post the sequence is even again and a reader that saw both increments
    /// accepts the new data
    auto end_write() noexcept -> void
    {
        (void)m_sequence.fetch_add(1, Order::Release);
    }

    /// Reads a consistent snapshot, retrying while a write is in progress or
    /// overlapped the read.
    ///
    /// @tparam F the sampler type; `{ F& } -> value` must be `noexcept`
    /// @param sampler called once per attempt; it reads the protected data and
    /// returns a copy of it
    /// @return the first sampled value whose sequence was even and unchanged
    /// across the read
    /// @note The sampler can run any number of times, including zero while an
    /// odd sequence is observed. It must not have effects that cannot be
    /// repeated, and it must not itself write the protected data.
    template<typename F>
        requires requires(F& sampler) {
            { sampler() } noexcept;
        }
    [[nodiscard]] auto read(F&& sampler) const noexcept
        -> remove_cv_t<remove_reference_t<decltype(sampler())>>
    {
        for (;;)
        {
            usize const before = m_sequence.load_acquire();
            if ((before & 1) != 0)
            {
                continue;
            }

            auto value = sampler();
            // The fence orders the sampler's loads before the second sample: an
            // acquire load alone would let them move after it.
            atomic_thread_fence(Order::Acquire);
            if (m_sequence.load_relaxed() == before)
            {
                return value;
            }
        }
    }

private:
    Atomic<usize> m_sequence{};  ///< even when idle, odd while a writer is active
};
}  // namespace dreadstd::sync
