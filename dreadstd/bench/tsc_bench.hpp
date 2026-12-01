#pragma once

/// @file tsc_bench.hpp
/// @brief Line rate and p99 latency, measured against a caller-supplied cycle
/// clock.
///
/// Two measurements, because a datapath needs both and they fail differently:
///
/// - **Throughput** -- `time_lines` runs an operation over a fixed number of
/// 64-byte lines and
///   returns the cycle count of the fastest run. A line rate per second is that
///   count divided by the clock's frequency, so the frequency has to be stated
///   by the caller (`tsc_bench.cpp` for the hosted run, the kernel's boot
///   calibration in-kernel).
/// - **Latency** -- `sample_cycles` times one call at a time and leaves the
/// samples, and
///   `summarize` reduces them to p50/p99/p999/max. A p99 is a distribution
///   claim: an average hides the one call in a hundred that takes ten times as
///   long, which is the call a forwarding hop budget is about.
///
/// **The clock is a template parameter, and that is the kernel integration
/// point.** `CycleClock` is a static, `noexcept`, `u64`-returning `now()`. The
/// hosted driver supplies `rdtsc` behind an `lfence`; a kernel supplies the
/// same counter its own way (serialized `rdtsc`, or the architecture's
/// equivalent). Nothing in this header reads a counter, allocates, calls into
/// the standard library, or prints: it depends on `dreadstd/core/nums.hpp` and
/// nothing else, so the same functions compile in the kernel build.
///
/// **The operation is a callable** taking the iteration index (`op(i)`).
/// Passing the index rather than a pointer keeps the caller's cursor its own
/// business: a line-rate op walks buffers, a latency op ignores the argument,
/// and neither shape is baked into the harness.
///
/// @unc The clock's stability and resolution are the clock's claim, not
/// this header's. `rdtsc` counts at a fixed nominal frequency, so a turbo'd
/// core measures the same number as an idle one -- which is what makes the
/// number comparable across runs, and also means it is not wall-clock time. An
/// in-kernel run has to keep the measured region free of interrupts and
/// preemption or the p99 is the interrupt handler's; nothing here detects
/// either. The loop bodies are not pinned to a core, so a migration between
/// `now()` calls lands in the sample. Neither measurement says anything about a
/// different machine: a committed threshold is a bound on the hardware it was
/// recorded on.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/narrow.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/widths.hpp>

namespace tsc
{
using dreadstd::core::Array;
using dreadstd::core::narrow_cast;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::usize;

/// A monotonic 64-bit cycle counter.
///
/// Delivery is free: the only requirement is that `now()` does not throw and
/// returns a count that only increases. A counter that steps backwards makes a
/// delta a huge unsigned number, which the thresholds then fail on.
template<typename C>
concept CycleClock = requires {
    { C::now() } noexcept;
} && requires {
    { static_cast<u64>(C::now()) } noexcept;
};

/// Runs `op` over `lines` iterations `repeats` times and returns the fastest
/// run, in cycles.
///
/// The minimum, not the mean: a scheduler tick, a migration or a frequency
/// event can only make a run slower, so the fastest run is the closest reading
/// of the code under test. An operation that is deleted as dead code measures
/// zero, so the caller's `op` has to write something observable
/// (`volatile` in the hosted driver).
///
/// @param op the operation, called as `op(i)` for `i` in `[0, lines)`
/// @param lines how many lines one run covers
/// @param repeats how many runs to time; 1 is allowed but noisy
/// @return cycle count of the fastest run
template<CycleClock C, typename Op>
[[nodiscard]] auto time_lines(Op&& op, u64 lines, u32 repeats) noexcept -> u64
{
    u64 best{narrow_cast<u64>(-1)};
    for (u32 run{0}; run < repeats; ++run)
    {
        u64 const start{C::now()};
        for (u64 i{0}; i < lines; ++i)
        {
            op(i);
        }
        u64 const elapsed{C::now() - start};
        if (elapsed < best)
        {
            best = elapsed;
        }
    }
    return best;
}

/// Times `count` single calls of `op` and writes each one's cycle count to
/// `samples`.
///
/// One clock read before and one after each call, so the reading includes the
/// two counter reads. That cost is constant and small, but it is part of every
/// sample: a p99 of 40 cycles on an operation that costs 30 is telling you
/// about the harness too.
///
/// @param op the operation, called as `op(i)` once per sample
/// @param samples the caller's array, at least `count` long
/// @param count how many samples to take
template<CycleClock C, typename Op>
auto sample_cycles(Op&& op, u64* samples, usize count) noexcept -> void
{
    for (usize i{0}; i < count; ++i)
    {
        u64 const start{C::now()};
        op(i);
        samples[i] = C::now() - start;
    }
}

/// The shape of a latency distribution, in cycles.
struct Latency
{
    u64 p50{0};   ///< the median sample
    u64 p99{0};   ///< nearest rank above 99% of the distribution
    u64 p999{0};  ///< nearest rank above 99.9%
    u64 max{0};   ///< the slowest sample, interrupts and all
};

/// Sorts `samples` in place, ascending.
///
/// Insertion sort, deliberately: the sample counts this is used with are
/// thousands, the sort runs after the timed region rather than inside it, and
/// it is ten lines with no allocation and no dependency -- which is what lets
/// this header compile in the kernel. A larger sample set wants a counting or
/// radix pass instead.
///
/// @param samples the samples to sort
/// @param count how many there are
inline auto sort_samples(u64* samples, usize count) noexcept -> void
{
    for (usize i{1}; i < count; ++i)
    {
        u64 const value{samples[i]};
        usize j{i};
        while (j > 0 && samples[j - 1] > value)
        {
            samples[j] = samples[j - 1];
            --j;
        }
        samples[j] = value;
    }
}

/// The nearest-rank percentile of an ascending sample array.
///
/// @param sorted the samples, already ascending
/// @param count how many there are
/// @param numer the percentile's numerator, e.g. 99
/// @param denom the percentile's denominator, e.g. 100
/// @return the sample at or above `numer/denom` of the distribution, or `0`
/// when `count` is zero
[[nodiscard]] inline auto rank_of(u64 const* sorted, usize count, u32 numer,
                                  u32 denom) noexcept -> u64
{
    if (count == 0)
    {
        return 0;
    }
    usize const rank{(count * numer + denom - 1) /
                     denom};  // ceil, so 99/100 of 100 is the 99th
    return sorted[rank == 0 ? 0 : rank - 1];
}

/// Sorts the samples and reduces them to the reported percentiles.
///
/// @param samples the samples; sorted in place
/// @param count how many there are
/// @return the distribution's p50, p99, p999 and max
[[nodiscard]] inline auto summarize(u64* samples, usize count) noexcept
    -> Latency
{
    sort_samples(samples, count);
    Latency out;
    out.p50  = rank_of(samples, count, 50, 100);
    out.p99  = rank_of(samples, count, 99, 100);
    out.p999 = rank_of(samples, count, 999, 1000);
    out.max  = count == 0 ? 0 : samples[count - 1];
    return out;
}
}  // namespace tsc
