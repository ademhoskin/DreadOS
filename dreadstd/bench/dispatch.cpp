// Benchmark: dispatch mechanisms, so the Variant decision has numbers.
//
// This is a prototype, not the library. The question is what `visit` should
// compile to and whether a Variant is worth adopting library-wide "for speed",
// so the shapes are written here and measured here; the real type gets built
// only for the shape that wins.
//
// Four dispatches over the same work:
//   1. tag + if/else, two arms          (what Result-shaped code does today)
//   2. prototype variant + visit, two arms
//   3. tag + switch, eight arms          (what a datapath does today)
//   4. virtual call, eight arms          (what a Variant would replace)
//
// Each runs twice: a uniform arm distribution and a skewed one (80% arm 0).
// The skew matters more than the average: a branch predictor learns the hot arm
// and a jump table cannot, which is exactly the trade being decided.
//
// Run with `just bench`. Not part of `just check`: a benchmark that runs on
// every commit is a benchmark people stop reading.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/widths.hpp>

#include <cstdio>
#include <ctime>

using dreadstd::core::u32;
using dreadstd::core::u64;

namespace
{
using dreadstd::core::Array;
using dreadstd::core::u8;
using dreadstd::core::usize;

/// Written by every loop and read once, so the optimizer cannot delete the
/// work.
u64 volatile g_sink{0};

inline constexpr usize ARMS{8};
inline constexpr u32 ITERATIONS{4'000'000};

/// The tag stream is precomputed so the distribution is a property of the data
/// the loop reads, not a branch inside the timed region. Generating it inline
/// would charge every row for the generator's own branch, which is how a
/// benchmark "shows" that skew hurts dispatch.
inline constexpr u32 TAGS{4096};
Array<u8, TAGS> g_tags{};

auto fill_tags(bool skewed) -> void
{
    for (u32 i{0}; i < TAGS; ++i)
    {
        g_tags[i] = static_cast<u8>(skewed ? ((i % 10) < 8 ? 0 : (i % ARMS))
                                           : (i % ARMS));
    }
}

auto tag_at(u32 i) -> u32
{
    return g_tags[i & (TAGS - 1)];
}

template<typename F> auto time_ns(F&& body) -> double
{
    timespec start{};
    timespec end{};
    clock_gettime(CLOCK_MONOTONIC_RAW, &start);
    body();
    clock_gettime(CLOCK_MONOTONIC_RAW, &end);
    auto const ns{static_cast<double>(end.tv_sec - start.tv_sec) * 1e9 +
                  static_cast<double>(end.tv_nsec - start.tv_nsec)};
    return ns / static_cast<double>(ITERATIONS);
}

// ---------------------------------------------------------------------------
// Payloads: eight small arms of the same shape, so the dispatch is what is
// being measured and not the work.
// ---------------------------------------------------------------------------

struct A0
{
    u32 x;
};
struct A1
{
    u32 x;
};
struct A2
{
    u32 x;
};
struct A3
{
    u32 x;
};
struct A4
{
    u32 x;
};
struct A5
{
    u32 x;
};
struct A6
{
    u32 x;
};
struct A7
{
    u32 x;
};

template<typename A> inline auto run_arm(A const& a) -> u32
{
    return (a.x * 3u) ^ 0x9E3779B9u;
}

// ---------------------------------------------------------------------------
// 1. tag + if/else, two arms
// ---------------------------------------------------------------------------

struct Tagged2
{
    u32 tag;
    u32 payload;
};

auto dispatch_tagged2(Tagged2 const& v) -> u32
{
    if (v.tag == 0)
    {
        return run_arm(A0{.x = v.payload});
    }
    return run_arm(A1{.x = v.payload});
}

// ---------------------------------------------------------------------------
// 2. prototype variant + visit, two arms (all-arms-live storage, like Result)
// ---------------------------------------------------------------------------

struct ProtoVariant2
{
    u32 tag;
    u32 a0;
    u32 a1;
};

template<typename F> auto visit_proto2(ProtoVariant2 const& v, F&& f) -> u32
{
    switch (v.tag)
    {
    case 0:
        return f(A0{.x = v.a0});
    default:
        return f(A1{.x = v.a1});
    }
}

auto dispatch_variant2(ProtoVariant2 const& v) -> u32
{
    return visit_proto2(v, [](auto const& arm) -> u32 { return run_arm(arm); });
}

// ---------------------------------------------------------------------------
// 3. tag + switch, eight arms
// ---------------------------------------------------------------------------

struct Tagged8
{
    u32 tag;
    u32 payload;
};

auto dispatch_switch8(Tagged8 const& v) -> u32
{
    switch (v.tag)
    {
    case 0:
        return run_arm(A0{.x = v.payload});
    case 1:
        return run_arm(A1{.x = v.payload});
    case 2:
        return run_arm(A2{.x = v.payload});
    case 3:
        return run_arm(A3{.x = v.payload});
    case 4:
        return run_arm(A4{.x = v.payload});
    case 5:
        return run_arm(A5{.x = v.payload});
    case 6:
        return run_arm(A6{.x = v.payload});
    default:
        return run_arm(A7{.x = v.payload});
    }
}

// ---------------------------------------------------------------------------
// 4. prototype variant + visit, eight arms
// ---------------------------------------------------------------------------

struct ProtoVariant8
{
    u32 tag;
    Array<u32, ARMS> arms{};
};

template<typename F> auto visit_proto8(ProtoVariant8 const& v, F&& f) -> u32
{
    switch (v.tag)
    {
    case 0:
        return f(A0{.x = v.arms[0]});
    case 1:
        return f(A1{.x = v.arms[1]});
    case 2:
        return f(A2{.x = v.arms[2]});
    case 3:
        return f(A3{.x = v.arms[3]});
    case 4:
        return f(A4{.x = v.arms[4]});
    case 5:
        return f(A5{.x = v.arms[5]});
    case 6:
        return f(A6{.x = v.arms[6]});
    default:
        return f(A7{.x = v.arms[7]});
    }
}

auto dispatch_variant8(ProtoVariant8 const& v) -> u32
{
    return visit_proto8(v, [](auto const& arm) -> u32 { return run_arm(arm); });
}

// ---------------------------------------------------------------------------
// 5. virtual call, eight arms
// ---------------------------------------------------------------------------

struct Base
{
    virtual ~Base()                 = default;
    virtual auto run() const -> u32 = 0;
};

template<usize I> struct Derived : Base
{
    explicit Derived(u32 value) : x(value)
    {
    }

    u32 x;
    auto run() const -> u32 override
    {
        return run_arm(A0{.x = x});
    }
};

auto dispatch_virtual8(Base const* b) -> u32
{
    return b->run();
}
}  // namespace

auto main() -> int
{
    // Inputs, so the loops read memory the way a real dispatch does.
    Tagged2 tagged2{};
    ProtoVariant2 variant2{};
    Tagged8 tagged8{};
    ProtoVariant8 variant8{};
    Derived<0> d0{7};
    Derived<1> d1{7};
    Derived<2> d2{7};
    Derived<3> d3{7};
    Derived<4> d4{7};
    Derived<5> d5{7};
    Derived<6> d6{7};
    Derived<7> d7{7};
    Base const* virtuals[ARMS] = {&d0, &d1, &d2, &d3, &d4, &d5, &d6, &d7};

    for (u32 mode{0}; mode < 2; ++mode)
    {
        fill_tags(mode != 0);
        std::printf("\n%s distribution\n",
                    mode == 0 ? "uniform" : "skewed (80% arm 0)");

        auto const t_tagged2{time_ns(
            [&] -> void
            {
                u64 sum{0};
                for (u32 i{0}; i < ITERATIONS; ++i)
                {
                    tagged2.tag      = tag_at(i) == 0 ? 0u : 1u;
                    tagged2.payload  = i;
                    sum             += dispatch_tagged2(tagged2);
                }
                g_sink = sum;
            })};

        auto const t_variant2{time_ns(
            [&] -> void
            {
                u64 sum{0};
                for (u32 i{0}; i < ITERATIONS; ++i)
                {
                    variant2.tag  = tag_at(i) == 0 ? 0u : 1u;
                    variant2.a0   = i;
                    variant2.a1   = i;
                    sum          += dispatch_variant2(variant2);
                }
                g_sink = sum;
            })};

        auto const t_switch8{time_ns(
            [&] -> void
            {
                u64 sum{0};
                for (u32 i{0}; i < ITERATIONS; ++i)
                {
                    tagged8.tag      = tag_at(i);
                    tagged8.payload  = i;
                    sum             += dispatch_switch8(tagged8);
                }
                g_sink = sum;
            })};

        auto const t_variant8{time_ns(
            [&] -> void
            {
                u64 sum{0};
                for (u32 i{0}; i < ITERATIONS; ++i)
                {
                    // Only the live arm is written: an all-arms-live layout
                    // costs its size in cache, not a store to every arm on
                    // every construction.
                    auto const arm{tag_at(i)};
                    variant8.tag        = arm;
                    variant8.arms[arm]  = i;
                    sum                += dispatch_variant8(variant8);
                }
                g_sink = sum;
            })};

        auto const t_virtual8{time_ns(
            [&] -> void
            {
                u64 sum{0};
                for (u32 i{0}; i < ITERATIONS; ++i)
                {
                    sum += dispatch_virtual8(virtuals[tag_at(i)]);
                }
                g_sink = sum;
            })};

        std::printf("  two arms   tag+if      %6.2f ns/op\n", t_tagged2);
        std::printf("  two arms   variant     %6.2f ns/op\n", t_variant2);
        std::printf("  eight arms tag+switch  %6.2f ns/op\n", t_switch8);
        std::printf("  eight arms variant     %6.2f ns/op\n", t_variant8);
        std::printf("  eight arms virtual     %6.2f ns/op\n", t_virtual8);
    }

    std::printf("\nlayout: Tagged2=%zu ProtoVariant2=%zu Tagged8=%zu "
                "ProtoVariant8=%zu\n",
                sizeof(Tagged2), sizeof(ProtoVariant2), sizeof(Tagged8),
                sizeof(ProtoVariant8));
    return 0;
}
