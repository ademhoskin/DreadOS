// Benchmark: the TSC harness, hosted. Two numbers, one committed threshold
// table.
//
// T11.04 asks for 64-byte line rate and p99 latency, recorded per commit. The
// kernel this eventually runs in is not in this repository, so what lives here
// is the harness
// (`tsc_bench.hpp`, freestanding and clock-parameterised), the hosted driver
// that runs it on a development machine, and `bench/thresholds.txt`, the bounds
// those two numbers are compared against.
//
//   1. throughput: `fill_line` writes one 64-byte line, 8 KiB lines per run,
//   best of 8 runs, so
//      the reported figure is cycles per 64-byte line and the line rate derived
//      from the TSC frequency measured at startup.
//   2. latency: `ring_roundtrip` pushes one 64-byte line through a
//   `dreadstd::core::RingBuffer` and pops it
//      back, one call at a time, so the samples are the distribution a
//      forwarding hop sees.
//
// **The kernel integration point** is the clock. A kernel supplies a type with
// `static auto now() noexcept -> u64` reading its own serialized TSC, then
// calls the same `tsc::time_lines<KernelClock>` and
// `tsc::sample_cycles<KernelClock>` with the operation it wants measured;
// `bench/thresholds.txt` is compared the same way, from the kernel's own
// reporting code. The TSC frequency is the one figure the kernel has to state
// for a per-second rate, because only the kernel can read the counter's nominal
// rate out of the CPU's clock ratio at boot.
//
// Run with `just bench-tsc`. Not part of `just check`, for the reason `just
// bench` is not: a benchmark that runs on every commit is one people stop
// reading. It does compare against the thresholds and exits nonzero when one is
// crossed -- a bound, not a measurement, so it is run deliberately and never as
// a side effect of a test run.

#include "tsc_bench.hpp"

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/ring.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

using dreadstd::core::Array;
using dreadstd::core::Span;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreadstd::core::usize;

namespace
{
// `xxd -i` output: `k_thresholds_text[]` and `k_thresholds_text_len`, promoted
// to `constexpr` by cmake/embed_thresholds.cmake. Generated into the build
// directory from bench/thresholds.txt, so the table in the binary is the
// committed table and it is parsed by the compiler.
#include "thresholds_embed.inc"
}  // namespace

namespace
{
using dreadstd::core::u32;

/// Bytes in the line this harness measures in. One cache line, and the floor an
/// Ethernet frame fills: a 64-byte frame is 84 bytes on the wire and that
/// arithmetic lives in the inventory.
inline constexpr usize LINE{64};

/// Lines in the throughput buffer. 64 KiB: larger than L2 on a small core, so
/// the loop is not a cache-resident toy, and small enough that the whole buffer
/// is a static array here.
inline constexpr usize BUF_LINES{1024};

/// Lines one timed run covers, and how many runs are timed. The best run is
/// reported.
inline constexpr u64 LINES_PER_RUN{8192};
inline constexpr u32 RUNS{8};

/// Latency samples per run. 4096 puts the p999 at the fourth-slowest sample,
/// which is the point below which a single tail event is still visible rather
/// than averaged away.
inline constexpr usize SAMPLES{4096};

/// Written by every measured operation and read once, so the optimizer cannot
/// delete the work and the run cannot silently measure an empty loop.
u64 volatile g_sink{0};

alignas(64) Array<u8, BUF_LINES * LINE> g_lines{};

/// One 64-byte line written as eight 8-byte stores. The write is `volatile` so
/// it survives optimization; the bytes stored vary with the iteration so the
/// store unit sees different data instead of a retried identical line.
auto fill_line(u64 i) noexcept -> void
{
    auto* line{
        reinterpret_cast<u64 volatile*>(&g_lines[(i % BUF_LINES) * LINE])};
    u64 const base{i * 8};
    for (usize w{0}; w < LINE / sizeof(u64); ++w)
    {
        line[w] = base + w;
    }
}

/// The kernel's counter is a serialized read of the timestamp counter. `lfence`
/// before `rdtsc` stops the counter being read before the preceding
/// instructions retire: without it the two reads that bracket a timed region
/// can both be hoisted above the work, which produces a small number that looks
/// like a fast operation.
struct HostClock
{
    static auto now() noexcept -> u64
    {
#if defined(__x86_64__)
        __builtin_ia32_lfence();
        return static_cast<u64>(__builtin_ia32_rdtsc());
#else
        // No TSC here: monotonic nanoseconds stand in, so the harness still
        // runs off x86-64. The committed thresholds are TSC cycles and lines
        // per second on x86-64, so a run here is not comparable to them --
        // `k_counts_cycles` is what the driver reports.
        timespec now{};
        clock_gettime(CLOCK_MONOTONIC_RAW, &now);
        return (static_cast<u64>(now.tv_sec) * 1'000'000'000u) +
               static_cast<u64>(now.tv_nsec);
#endif
    }
};

#if defined(__x86_64__)
inline constexpr bool k_counts_cycles{true};
#else
inline constexpr bool k_counts_cycles{false};
#endif

auto nanos_between(timespec const& start, timespec const& end) -> u64
{
    auto const secs{static_cast<u64>(end.tv_sec - start.tv_sec)};
    auto const nanos{static_cast<u64>(end.tv_nsec - start.tv_nsec)};
    return (secs * 1'000'000'000u) + nanos;
}

/// The counter's frequency, measured against `CLOCK_MONOTONIC_RAW`.
///
/// Needed to turn cycles into a rate; it is not needed for a latency number,
/// which is already in cycles. The window is a wall-clock spin, not a sleep: a
/// sleep would measure the sleep timer. Only the kernel can do better, reading
/// the nominal rate from the CPU's clock ratio at boot.
auto counter_hz() -> u64
{
    timespec start{};
    timespec end{};
    clock_gettime(CLOCK_MONOTONIC_RAW, &start);
    u64 const first{HostClock::now()};
    u64 elapsed{0};
    do
    {
        clock_gettime(CLOCK_MONOTONIC_RAW, &end);
        elapsed = nanos_between(start, end);
    } while (elapsed < 20'000'000u);
    u64 const second{HostClock::now()};
    return ((second - first) * 1'000'000'000u) / elapsed;
}

/// A measured number and the name the threshold table uses for it.
struct Reading
{
    char const* name;
    u64 value;
};

/// One row of `bench/thresholds.txt`.
struct Threshold
{
    Array<char, 48> name{};
    Array<char, 8> kind{};
    u64 limit;
    Array<char, 24> unit{};
};

/// The whole committed table, parsed at compile time.
struct ThresholdTable
{
    Array<Threshold, 32> rows{};
    usize count;
    bool valid;
};

/// @return whether `byte` separates fields or pads a line
constexpr auto is_blank(unsigned char byte) noexcept -> bool
{
    return byte == ' ' || byte == '\t' || byte == '\r';
}

/// @return whether `text` is all decimal digits and the value fits in a `u64`
constexpr auto parse_limit(Span<unsigned char const> text, u64& out) noexcept
    -> bool
{
    if (text.empty())
    {
        return false;
    }
    u64 value{0};
    for (unsigned char const digit_byte : text)
    {
        if (digit_byte < '0' || digit_byte > '9')
        {
            return false;
        }
        u64 const digit{static_cast<u64>(digit_byte - '0')};
        if (value > (~u64{0} - digit) / 10)
        {
            return false;
        }
        value = (value * 10) + digit;
    }
    out = value;
    return true;
}

/// Copies one token into a fixed field. A token that does not fit with its
/// terminator is malformed, not truncated: a cut-off name would silently match
/// nothing.
constexpr auto copy_field(char* field, usize capacity,
                          Span<unsigned char const> token) noexcept -> bool
{
    if (token.size() >= capacity)
    {
        return false;
    }
    for (usize i{0}; i < token.size(); ++i)
    {
        field[i] = static_cast<char>(token[i]);
    }
    return true;
}

/// Parses the table embedded by `xxd -i`. `valid` is false when a line is not
/// four fields or a limit is not a decimal integer; the caller is a
/// `static_assert`, so a malformed committed table fails the build.
///
/// The format is one row per line, `name kind limit unit`, and `#` starts a
/// comment. Rows are not parsed into anything clever: a threshold file that
/// needs a parser is a threshold file nobody reads.
constexpr auto parse_thresholds(Span<unsigned char const> text) noexcept
    -> ThresholdTable
{
    ThresholdTable table{};
    usize pos{0};
    while (pos < text.size())
    {
        usize end{pos};
        while (end < text.size() && text[end] != '\n')
        {
            ++end;
        }
        Span<unsigned char const> const line{text.subspan(pos, end - pos)};
        pos = end + 1;

        usize at{0};
        while (at < line.size() && is_blank(line[at]))
        {
            ++at;
        }
        if (at == line.size() || line[at] == '#')
        {
            continue;
        }

        Array<Span<unsigned char const>, 4> token{};
        usize fields{0};
        while (at < line.size() && fields < 4)
        {
            usize const begin{at};
            while (at < line.size() && !is_blank(line[at]))
            {
                ++at;
            }
            token[fields++] = line.subspan(begin, at - begin);
            while (at < line.size() && is_blank(line[at]))
            {
                ++at;
            }
        }
        // A fifth field is a row with a typo, not a row with an extra: refuse
        // it rather than ignoring the bytes that say what the row meant.
        if (fields != 4 || at != line.size() || table.count == 32)
        {
            return table;
        }
        Threshold& row{table.rows[table.count]};
        if (!copy_field(row.name.data(), sizeof(row.name), token[0]) ||
            !copy_field(row.kind.data(), sizeof(row.kind), token[1]) ||
            !parse_limit(token[2], row.limit) ||
            !copy_field(row.unit.data(), sizeof(row.unit), token[3]))
        {
            return table;
        }
        ++table.count;
    }
    table.valid = true;
    return table;
}

inline constexpr ThresholdTable k_thresholds{
    parse_thresholds(Span<unsigned char const>{k_thresholds_text})};
static_assert(k_thresholds_text_len == sizeof k_thresholds_text,
              "xxd length disagrees with array");
static_assert(k_thresholds.valid,
              "bench/thresholds.txt is not 'name kind limit unit' rows");
static_assert(k_thresholds.count > 0, "bench/thresholds.txt has no rows");

/// Compares every reading against its threshold and every threshold against a
/// reading, so a row that stops being measured and a measurement that stops
/// having a bound both fail.
auto compare(Threshold const* table, int rows, Reading const* readings,
             usize reading_count) -> int
{
    int failures{0};
    for (int i{0}; i < rows; ++i)
    {
        Threshold const& row{table[i]};
        Reading const* reading{nullptr};
        for (usize r{0}; r < reading_count; ++r)
        {
            if (std::strcmp(readings[r].name, row.name.data()) == 0)
            {
                reading = &readings[r];
            }
        }
        if (reading == nullptr)
        {
            std::printf("  FAIL  %-24s no reading for this row\n",
                        row.name.data());
            ++failures;
            continue;
        }
        bool const is_min{std::strcmp(row.kind.data(), "min") == 0};
        bool const is_max{std::strcmp(row.kind.data(), "max") == 0};
        if (!is_min && !is_max)
        {
            std::printf("  FAIL  %-24s kind '%s' is neither min nor max\n",
                        row.name.data(), row.kind.data());
            ++failures;
            continue;
        }
        bool const passes{is_min ? reading->value >= row.limit
                                 : reading->value <= row.limit};
        std::printf("  %s  %-24s %s %12llu %-20s got %llu\n",
                    passes ? "ok  " : "FAIL", row.name.data(), row.kind.data(),
                    static_cast<unsigned long long>(row.limit), row.unit.data(),
                    static_cast<unsigned long long>(reading->value));
        failures += passes ? 0 : 1;
    }
    for (usize r{0}; r < reading_count; ++r)
    {
        bool recorded{false};
        for (int i{0}; i < rows; ++i)
        {
            if (std::strcmp(table[i].name.data(), readings[r].name) == 0)
            {
                recorded = true;
            }
        }
        if (!recorded)
        {
            std::printf("  FAIL  %-24s measured but has no threshold\n",
                        readings[r].name);
            ++failures;
        }
    }
    return failures;
}
}  // namespace

auto main(int /*argc*/, char** /*argv*/) -> int
{
    using dreadstd::core::RingBuffer;

    u64 const hz{counter_hz()};
    std::printf("clock: %s, %.3f GHz measured against CLOCK_MONOTONIC_RAW\n",
                k_counts_cycles ? "rdtsc" : "monotonic nanoseconds",
                static_cast<double>(hz) / 1e9);

    // --- throughput: one 64-byte line per iteration --------------------------
    u64 const cycles{
        tsc::time_lines<HostClock>(&fill_line, LINES_PER_RUN, RUNS)};
    g_sink = cycles;

    u64 const milli_per_line{(cycles * 1000u) / LINES_PER_RUN};
    u64 const lines_per_sec{cycles == 0 ? 0 : (LINES_PER_RUN * hz) / cycles};
    // 64 bytes in, 64 bytes out: the line rate is reported both ways because
    // the inventory's target table is in frames per second and a link is sold
    // in bits per second.
    auto const gbit_per_sec{static_cast<double>(lines_per_sec) * 512.0 / 1e9};
    std::printf("\nline_rate_64b\n");
    std::printf("  %llu/%llu lines in %llu cycles over %u runs\n",
                static_cast<unsigned long long>(LINES_PER_RUN),
                static_cast<unsigned long long>(LINES_PER_RUN),
                static_cast<unsigned long long>(cycles), RUNS);
    std::printf("  %llu.%03llu cycles per 64-byte line\n",
                static_cast<unsigned long long>(milli_per_line / 1000u),
                static_cast<unsigned long long>(milli_per_line % 1000u));
    std::printf("  %.1f Mlines/s, %.1f Gbit/s of 64-byte lines\n",
                static_cast<double>(lines_per_sec) / 1e6, gbit_per_sec);

    // --- latency: one 64-byte push/pop round trip per sample -----------------
    alignas(64) static Array<u8, 4096> ring_storage{};
    alignas(64) static Array<u8, LINE> line_in{};
    alignas(64) static Array<u8, LINE> line_out{};
    static Array<u64, SAMPLES> samples{};

    RingBuffer ring{Span<u8>(ring_storage.data(), ring_storage.size())};

    // A span per call and a byte written into the source line: the point is a
    // real ring round trip, not a copy helper called directly.
    u64 moved{0};
    auto roundtrip{[&ring, &moved](u64 i) noexcept -> void
                   {
                       line_in[0] = static_cast<u8>(i);
                       usize const wrote{ring.push(
                           Span<u8 const>(line_in.data(), line_in.size()))};
                       usize const read{ring.pop(
                           Span<u8>(line_out.data(), line_out.size()))};
                       moved += wrote + read;
                   }};
    tsc::sample_cycles<HostClock>(roundtrip, samples.data(), SAMPLES);
    g_sink = moved + line_out[LINE - 1];

    // A push or pop that moved less than a line would make every sample a
    // mis-measurement rather than a fast one, so the totals are checked before
    // the distribution is reported.
    u64 const expected{static_cast<u64>(SAMPLES) * 2u * LINE};
    if (moved != expected)
    {
        std::printf("\nFAIL: ring moved %llu bytes, expected %llu\n",
                    static_cast<unsigned long long>(moved),
                    static_cast<unsigned long long>(expected));
        return 1;
    }

    tsc::Latency const lat{tsc::summarize(samples.data(), SAMPLES)};
    std::printf("\np99_ring_roundtrip_64b\n");
    std::printf("  %zu samples of one 64-byte push + pop\n", SAMPLES);
    std::printf("  p50 %llu, p99 %llu, p999 %llu, max %llu cycles\n",
                static_cast<unsigned long long>(lat.p50),
                static_cast<unsigned long long>(lat.p99),
                static_cast<unsigned long long>(lat.p999),
                static_cast<unsigned long long>(lat.max));

    // --- the thresholds ------------------------------------------------------
    Reading const readings[]{
        {         .name = "line_rate_64b", .value = lines_per_sec},
        {.name = "p99_ring_roundtrip_64b",       .value = lat.p99},
    };

    Threshold const* const table{k_thresholds.rows.data()};
    int const rows{static_cast<int>(k_thresholds.count)};
    std::printf("\nthresholds (embedded from bench/thresholds.txt)\n");
    int const failures{
        compare(table, rows, readings, sizeof(readings) / sizeof(readings[0]))};
    if (failures != 0)
    {
        std::printf("\nFAIL: %d threshold(s) crossed\n", failures);
        return 1;
    }
    std::printf("\nPASS: every reading is inside its recorded bound\n");
    return 0;
}
