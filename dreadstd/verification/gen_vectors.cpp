// Generates the differential vectors consumed by verification/*.lean.
//
// Every expected value in the output comes from the real header, not from a
// second model: this program includes <dreadstd/align.hpp>, <dreadstd/endian.hpp>,
// <dreadstd/narrow.hpp> and <dreadstd/nums.hpp> and prints what they return. The Lean
// checkers then evaluate their models on the same operands. A vector line is
//
//     <op> <type> [<type>] <operand...> <expected>
//
// with `ok <value>` / `err` for fallible operations and `true` / `false` for
// predicates. The first line records the host byte order, because `to_le` and
// `to_be` pick their body from it; the Lean checker reads the flag instead of
// assuming little-endian.
//
// Domains are bounded on purpose: a fixed boundary set crossed with itself plus
// a deterministic LCG sample. Nothing here enumerates 2^64.

#include <dreadstd/align.hpp>
#include <dreadstd/detail/limits.hpp>
#include <dreadstd/endian.hpp>
#include <dreadstd/narrow.hpp>
#include <dreadstd/nums.hpp>
#include <dreadstd/result.hpp>
#include <dreadstd/widths.hpp>

#include <bit>
#include <cstdint>
#include <cstdio>
#include <tuple>
#include <type_traits>
#include <vector>

using dreadstd::i16;
using dreadstd::i32;
using dreadstd::i64;
using dreadstd::i8;
using dreadstd::u16;
using dreadstd::u32;
using dreadstd::u64;
using dreadstd::u8;

namespace
{
using dreadstd::detail::max_value;
using dreadstd::detail::min_value;
using dreadstd::Result;
using dreadstd::usize;

/// Names and widths of the types the vectors cover.
template<typename T> struct Info;

template<> struct Info<u8>
{
    static constexpr char const* name = "u8";
};

template<> struct Info<u16>
{
    static constexpr char const* name = "u16";
};

template<> struct Info<u32>
{
    static constexpr char const* name = "u32";
};

template<> struct Info<u64>
{
    static constexpr char const* name = "u64";
};

template<> struct Info<i8>
{
    static constexpr char const* name = "i8";
};

template<> struct Info<i16>
{
    static constexpr char const* name = "i16";
};

template<> struct Info<i32>
{
    static constexpr char const* name = "i32";
};

template<> struct Info<i64>
{
    static constexpr char const* name = "i64";
};

/// A deterministic generator, so two runs produce the same vectors file.
class Lcg
{
public:
    auto next() -> std::uint64_t
    {
        m_state = m_state * 6364136223846793005ULL + 1442695040888963407ULL;
        return m_state;
    }

private:
    std::uint64_t m_state = 0x9e3779b97f4a7c15ULL;
};

/// Prints a value in the type's own signedness.
template<typename T> void print_value(T value)
{
    if constexpr (std::is_signed_v<T>)
    {
        std::printf("%lld", static_cast<long long>(value));
    }
    else
    {
        std::printf("%llu", static_cast<unsigned long long>(value));
    }
}

/// The interesting values of an unsigned type: zero, one, the small norms, the
/// top of the range, and the halfway point where sign reinterpretation flips.
template<typename T> auto sample_values() -> std::vector<T>
{
    using dreadstd::detail::max_value;

    std::vector<T> out;
    auto const max       = static_cast<unsigned long long>(max_value<T>());
    unsigned long long const candidates[] = {0ULL,
                                             1ULL,
                                             2ULL,
                                             3ULL,
                                             7ULL,
                                             8ULL,
                                             15ULL,
                                             16ULL,
                                             31ULL,
                                             32ULL,
                                             63ULL,
                                             64ULL,
                                             65ULL,
                                             127ULL,
                                             128ULL,
                                             129ULL,
                                             255ULL,
                                             256ULL,
                                             257ULL,
                                             511ULL,
                                             512ULL,
                                             1023ULL,
                                             1024ULL,
                                             max,
                                             max - 1,
                                             max - 2,
                                             max / 2,
                                             max / 2 + 1,
                                             max / 2 - 1};
    for (auto const candidate : candidates)
    {
        if (candidate <= max)
        {
            out.push_back(static_cast<T>(candidate));
        }
    }
    Lcg lcg;
    for (int i = 0; i < 256; ++i)
    {
        if constexpr (sizeof(T) == 8)
        {
            out.push_back(std::bit_cast<T>(lcg.next()));
        }
        else
        {
            out.push_back(static_cast<T>(lcg.next() % (max + 1ULL)));
        }
    }
    return out;
}

/// The same, for a signed type: both ends, the sign boundary, and samples.
template<typename T> auto sample_signed_values() -> std::vector<T>
{
    using dreadstd::detail::max_value;
    using dreadstd::detail::min_value;

    std::vector<T> out;
    auto const min = static_cast<long long>(min_value<T>());
    auto const max = static_cast<long long>(max_value<T>());
    long long const candidates[] = {0LL,   1LL,   2LL,   3LL,   7LL,   8LL,   15LL,  16LL,
                                    31LL,  32LL,  63LL,  64LL,  65LL,  127LL, 128LL, 129LL,
                                    255LL, 256LL, min,   min + 1, min + 2, max, max - 1, max - 2,
                                    -1LL,  -2LL};
    for (auto const candidate : candidates)
    {
        if (candidate >= min && candidate <= max)
        {
            out.push_back(static_cast<T>(candidate));
        }
    }
    Lcg lcg;
    for (int i = 0; i < 256; ++i)
    {
        // Any bit pattern is a representable T; going through the bits keeps
        // the conversion defined for 64-bit signed types.
        if constexpr (sizeof(T) == 8)
        {
            out.push_back(std::bit_cast<T>(lcg.next()));
        }
        else
        {
            unsigned long long const span =
                static_cast<unsigned long long>(max) - static_cast<unsigned long long>(min) + 1ULL;
            out.push_back(static_cast<T>(min + static_cast<long long>(lcg.next() % span)));
        }
    }
    return out;
}

/// Boundary values only: the LCG samples are added as pairs, never crossed, so
/// the file stays bounded.
template<typename T> auto boundary_values() -> std::vector<T>
{
    if constexpr (std::is_signed_v<T>)
    {
        auto out = sample_signed_values<T>();
        out.resize(out.size() - 256);
        return out;
    }
    else
    {
        auto out = sample_values<T>();
        out.resize(out.size() - 256);
        return out;
    }
}

template<typename T> auto values() -> std::vector<T>
{
    if constexpr (std::is_signed_v<T>)
    {
        return sample_signed_values<T>();
    }
    else
    {
        return sample_values<T>();
    }
}

/// One operand pair for the deterministic samples.
template<typename T> auto random_value(Lcg& lcg) -> T
{
    using dreadstd::detail::max_value;
    using dreadstd::detail::min_value;

    if constexpr (std::is_signed_v<T>)
    {
        if constexpr (sizeof(T) == 8)
        {
            return std::bit_cast<T>(lcg.next());
        }
        else
        {
            auto const min = static_cast<long long>(min_value<T>());
            auto const max = static_cast<long long>(max_value<T>());
            unsigned long long const span =
                static_cast<unsigned long long>(max) - static_cast<unsigned long long>(min) + 1ULL;
            return static_cast<T>(min + static_cast<long long>(lcg.next() % span));
        }
    }
    else
    {
        if constexpr (sizeof(T) == 8)
        {
            return std::bit_cast<T>(lcg.next());
        }
        else
        {
            auto const max = static_cast<unsigned long long>(max_value<T>());
            return static_cast<T>(lcg.next() % (max + 1ULL));
        }
    }
}

/// Prints `ok <value>` or `err` for a checked result.
template<typename T, typename E> void print_result(Result<T, E> const& result)
{
    if (result.has_value())
    {
        std::printf("ok ");
        print_value(*result);
    }
    else
    {
        std::printf("err");
    }
}

template<typename T> void emit_arithmetic_pair(T a, T b)
{
    using dreadstd::checked_add;
    using dreadstd::checked_mul;
    using dreadstd::checked_sub;
    using dreadstd::wrapping_add;
    using dreadstd::wrapping_mul;
    using dreadstd::wrapping_sub;

    auto const* name = Info<T>::name;
    std::printf("checked_add %s ", name);
    print_value(a);
    std::printf(" ");
    print_value(b);
    std::printf(" ");
    print_result(checked_add(a, b));
    std::printf("\nchecked_sub %s ", name);
    print_value(a);
    std::printf(" ");
    print_value(b);
    std::printf(" ");
    print_result(checked_sub(a, b));
    std::printf("\nchecked_mul %s ", name);
    print_value(a);
    std::printf(" ");
    print_value(b);
    std::printf(" ");
    print_result(checked_mul(a, b));
    std::printf("\nwrapping_add %s ", name);
    print_value(a);
    std::printf(" ");
    print_value(b);
    std::printf(" ");
    print_value(wrapping_add(a, b));
    std::printf("\nwrapping_sub %s ", name);
    print_value(a);
    std::printf(" ");
    print_value(b);
    std::printf(" ");
    print_value(wrapping_sub(a, b));
    std::printf("\nwrapping_mul %s ", name);
    print_value(a);
    std::printf(" ");
    print_value(b);
    std::printf(" ");
    print_value(wrapping_mul(a, b));
    std::printf("\n");
}

template<typename T> void emit_arithmetic()
{
    auto const edges = boundary_values<T>();
    for (auto const a : edges)
    {
        for (auto const b : edges)
        {
            emit_arithmetic_pair(a, b);
        }
    }
    Lcg lcg;
    for (int i = 0; i < 256; ++i)
    {
        emit_arithmetic_pair(random_value<T>(lcg), random_value<T>(lcg));
    }
}

/// `align_up<A>` takes A as a template parameter, so each alignment is a
/// separate instantiation. Everything here is emitted for one A of one type.
template<typename T, usize A> void emit_alignment_at()
{
    using dreadstd::align_down;
    using dreadstd::align_up;
    using dreadstd::checked_align_up;
    using dreadstd::is_aligned;

    constexpr auto max   = max_value<T>();
    constexpr auto mask  = static_cast<T>(A - 1);
    constexpr auto reach = static_cast<T>(max - mask);
    auto const* name     = Info<T>::name;

    std::vector<T> xs;
    auto const push = [&xs](T value) { xs.push_back(value); };
    auto const candidate = [](unsigned long long value) {
        return static_cast<T>(value <= static_cast<unsigned long long>(max) ? value : max);
    };
    push(T{});
    push(candidate(1));
    push(candidate(static_cast<unsigned long long>(A) - 1));
    push(candidate(static_cast<unsigned long long>(A)));
    push(candidate(static_cast<unsigned long long>(A) + 1));
    push(candidate(static_cast<unsigned long long>(A) * 2 - 1));
    push(candidate(static_cast<unsigned long long>(A) * 2));
    push(reach);
    if constexpr (reach > T{})
    {
        push(static_cast<T>(reach - 1));
    }
    push(max);
    if constexpr (max > T{})
    {
        push(static_cast<T>(max - 1));
    }

    for (auto const x : xs)
    {
        if (x <= reach)
        {
            std::printf("align_up %s %llu ", name, static_cast<unsigned long long>(A));
            print_value(x);
            std::printf(" ");
            print_value(align_up<A>(x));
            std::printf("\n");
        }
        std::printf("align_down %s %llu ", name, static_cast<unsigned long long>(A));
        print_value(x);
        std::printf(" ");
        print_value(align_down<A>(x));
        std::printf("\n");

        std::printf("checked_align_up %s %llu ", name, static_cast<unsigned long long>(A));
        print_value(x);
        std::printf(" ");
        print_result(checked_align_up<A>(x));
        std::printf("\n");

        std::printf("is_aligned %s %llu ", name, static_cast<unsigned long long>(A));
        print_value(x);
        std::printf(" %s\n", is_aligned<A>(x) ? "true" : "false");
    }
}

/// Calls `emit_alignment_at<T, A>` for every A whose mask fits in T.
template<typename T, usize A> void emit_alignment_at_if_fits()
{
    if constexpr (A - 1 <= static_cast<usize>(max_value<T>()))
    {
        emit_alignment_at<T, A>();
    }
}

template<typename T> void emit_alignment()
{
    emit_alignment_at_if_fits<T, 1>();
    emit_alignment_at_if_fits<T, 2>();
    emit_alignment_at_if_fits<T, 4>();
    emit_alignment_at_if_fits<T, 8>();
    emit_alignment_at_if_fits<T, 16>();
    emit_alignment_at_if_fits<T, 64>();
    emit_alignment_at_if_fits<T, 256>();
    emit_alignment_at_if_fits<T, 4096>();
    emit_alignment_at_if_fits<T, 65536>();
}

/// `is_power_of_two` is a run-time predicate, so one pass over the samples.
template<typename T> void emit_is_power_of_two()
{
    using dreadstd::is_power_of_two;

    for (auto const value : sample_values<T>())
    {
        std::printf("is_power_of_two %s ", Info<T>::name);
        print_value(value);
        std::printf(" %s\n", is_power_of_two(value) ? "true" : "false");
    }
}

/// Byte-order vectors for one unsigned width.
template<typename T> void emit_endian()
{
    using dreadstd::detail::byteswap;
    using dreadstd::from_be;
    using dreadstd::from_le;
    using dreadstd::to_be;
    using dreadstd::to_le;

    auto const* name = Info<T>::name;
    for (auto const value : sample_values<T>())
    {
        std::printf("byteswap %s ", name);
        print_value(value);
        std::printf(" ");
        print_value(byteswap(value));
        std::printf("\n");

        std::printf("to_le %s ", name);
        print_value(value);
        std::printf(" ");
        print_value(to_le(value));
        std::printf("\nfrom_le %s ", name);
        print_value(value);
        std::printf(" ");
        print_value(from_le(value));
        std::printf("\nto_be %s ", name);
        print_value(value);
        std::printf(" ");
        print_value(to_be(value));
        std::printf("\nfrom_be %s ", name);
        print_value(value);
        std::printf(" ");
        print_value(from_be(value));
        std::printf("\n");
    }
}

/// One `To`/`From` pair of the narrowing matrix.
template<typename To, typename From> void emit_narrow_pair()
{
    using dreadstd::narrow;
    using dreadstd::narrow_cast;

    auto const edges = boundary_values<From>();
    auto const samples = values<From>();
    for (auto const value : edges)
    {
        std::printf("narrow %s %s ", Info<To>::name, Info<From>::name);
        print_value(value);
        std::printf(" ");
        print_result(narrow<To>(value));
        std::printf("\nnarrow_cast %s %s ", Info<To>::name, Info<From>::name);
        print_value(value);
        std::printf(" ");
        print_value(narrow_cast<To>(value));
        std::printf("\n");
    }
    for (usize i = 32; i < 64; ++i)
    {
        auto const value = samples[samples.size() - 256 + i];
        std::printf("narrow %s %s ", Info<To>::name, Info<From>::name);
        print_value(value);
        std::printf(" ");
        print_result(narrow<To>(value));
        std::printf("\nnarrow_cast %s %s ", Info<To>::name, Info<From>::name);
        print_value(value);
        std::printf(" ");
        print_value(narrow_cast<To>(value));
        std::printf("\n");
    }
}

template<typename From, typename... To> void emit_narrow_to(std::tuple<To...>*)
{
    (emit_narrow_pair<To, From>(), ...);
}

template<typename From> void emit_narrow_from()
{
    using All = std::tuple<u8,
                           u16,
                           u32,
                           u64,
                           i8,
                           i16,
                           i32,
                           i64>;
    emit_narrow_to<From>(static_cast<All*>(nullptr));
}
}  // namespace

auto main() -> int
{
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    std::printf("host little\n");
#else
    std::printf("host big\n");
#endif

    emit_arithmetic<u8>();
    emit_arithmetic<u16>();
    emit_arithmetic<u32>();
    emit_arithmetic<u64>();
    emit_arithmetic<i8>();
    emit_arithmetic<i16>();
    emit_arithmetic<i32>();
    emit_arithmetic<i64>();

    emit_alignment<u8>();
    emit_alignment<u16>();
    emit_alignment<u32>();
    emit_alignment<u64>();

    emit_is_power_of_two<u8>();
    emit_is_power_of_two<u16>();
    emit_is_power_of_two<u32>();
    emit_is_power_of_two<u64>();

    emit_endian<u8>();
    emit_endian<u16>();
    emit_endian<u32>();
    emit_endian<u64>();

    emit_narrow_from<u8>();
    emit_narrow_from<u16>();
    emit_narrow_from<u32>();
    emit_narrow_from<u64>();
    emit_narrow_from<i8>();
    emit_narrow_from<i16>();
    emit_narrow_from<i32>();
    emit_narrow_from<i64>();

    return 0;
}
