#pragma once

/// @file seqlock.hpp
/// @brief A reader-fast, writer-rarely sequence lock over one counter.
///
/// One writer increments the sequence to odd with a release operation, updates
/// the protected data, then increments to even with another release. A reader
/// samples the sequence, reads the data, fences, and samples again: a changed
/// or odd value means it retried, so an accepted value was never observed
/// mid-update. One writer, many readers; the data is the caller's, sampled by
/// the callable passed to `read`. No allocation, no lock, no call except that
/// sampler, so a writer is safe in interrupt context; a reader retries while a
/// writer is active.
///
/// @unc The abstract machine, not the algorithm: the protected data is written
/// by the writer and read by readers without an atomic operation or a lock, so
/// C++ calls that a data race even when the sequence says the bytes are
/// consistent. The pattern is correct for the compiler and target this library
/// builds for only when the caller's sampler reads the data as a value the
/// target can tear and detect -- a plain struct of machine words -- and the
/// `tests/tsan_sync.cpp` stress case therefore uses atomics in the payload so
/// ThreadSanitizer is checking the protocol rather than reporting the race the
/// protocol is designed around. A reader that is preempted mid-sample can
/// starve while the writer runs, and nothing bounds the retry count. Two
/// writers, a writer that faults between `begin_write` and `end_write`, or a
/// caller that lets the sequence counter wrap past an odd value are not
/// detected. A reader callback that has side effects has them once per attempt,
/// not once per `read`, and no `read` is guaranteed to be the last one after a
/// write finishes
/// -- only that every accepted value is internally consistent.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/detail/utility.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/sync/atomic.hpp>

namespace dreadstd::sync
{
using dreadstd::core::detail::remove_cv_t;
using dreadstd::core::detail::forward;
using dreadstd::core::detail::remove_reference_t;
using dreadstd::core::usize;
using dreadstd::core::Unit;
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
    auto begin_write() noexcept -> Unit
    {
        (void)m_sequence.fetch_add(1, Order::Release);
        return Unit{};
    }

    /// Marks the end of a write, publishing the data with release ordering.
    ///
    /// @pre the calling thread called `begin_write` and has finished writing
    /// @post the sequence is even again and a reader that saw both increments
    /// accepts the new data
    auto end_write() noexcept -> Unit
    {
        (void)m_sequence.fetch_add(1, Order::Release);
        return Unit{};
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
            usize const before{m_sequence.load_acquire()};
            if ((before & usize{1}) != 0)
            {
                continue;
            }

            auto value{forward<F>(sampler)()};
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
    Atomic<usize> m_sequence;  ///< even when idle, odd while a writer is active
};
}  // namespace dreadstd::sync
