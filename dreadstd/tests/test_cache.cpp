// Tests for dreadstd::mm::cache_maintenance -- the DMA coherence calls, through
// a caller-supplied architecture.
//
// The architecture is a fake: a maintenance call is a log entry, and the driver
// sequences below are the header's ordering contract written out. That is the
// only way to observe "flush before the device is told to read, invalidate
// after the device finished writing" from outside: the real thing is a cache
// hierarchy and a device, neither of which a test can hold.
//
// The refusals are asked through the concept, not through a compile-fail case:
// `CacheArch` is a constraint, so `!CacheArch<T>` answers whether the policy
// would reject the architecture.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/mm/cache.hpp>

#include <doctest/doctest.h>

using dreadstd::mm::CacheMaintenance;
using dreadstd::core::usize;

namespace
{
using dreadstd::core::Array;
using dreadstd::mm::CacheArch;
using dreadstd::core::Unit;

/// Room for the longest driver sequence below.
constexpr usize LOG_CAPACITY{8};

/// One call the fake recorded, or one step of the driver sequence around it.
struct Call
{
    char kind;   ///< `'f'`/`'i'`/`'l'` maintenance, `'d'`/`'c'`/`'r'` the
                 ///< driver's device steps
    usize addr;  ///< the address the call was given
    usize len;   ///< the length the call was given; 1 for a single line
};

Array<Call, LOG_CAPACITY> g_log{};
usize g_calls{0};

auto reset_log() -> void
{
    g_calls = 0;
}

auto record(char kind, usize addr, usize len) -> void
{
    if (g_calls < LOG_CAPACITY)
    {
        g_log[g_calls] = Call{.kind = kind, .addr = addr, .len = len};
        ++g_calls;
    }
}

/// The architecture under test: maintenance is a log entry.
struct FakeArch
{
    static auto flush(usize addr, usize len) noexcept -> Unit
    {
        record('f', addr, len);
        return Unit{};
    }

    static auto invalidate(usize addr, usize len) noexcept -> Unit
    {
        record('i', addr, len);
        return Unit{};
    }

    static auto flush_line(usize addr) noexcept -> Unit
    {
        record('l', addr, 1);
        return Unit{};
    }
};

// The concept's refusals. Each hook is required: an architecture that only
// flushes leaves the device's writes unreadable, and one that only invalidates
// leaves the device reading stale memory.

/// Half the contract: nothing writes the CPU's lines back.
struct MissingFlush
{
    static auto invalidate(usize addr, usize len) noexcept -> Unit;
    static auto flush_line(usize addr) noexcept -> Unit;
};

/// Half the contract, from the other side.
struct MissingInvalidate
{
    static auto flush(usize addr, usize len) noexcept -> Unit;
    static auto flush_line(usize addr) noexcept -> Unit;
};

/// The single-line form is not decoration: a driver that hands over one
/// descriptor at a time uses it, so it is required too.
struct MissingFlushLine
{
    static auto flush(usize addr, usize len) noexcept -> Unit;
    static auto invalidate(usize addr, usize len) noexcept -> Unit;
};

/// Not `noexcept`: the call would have a failure to report and no way to report
/// it.
struct ThrowingFlush
{
    static auto flush(usize addr, usize len) -> Unit;
    static auto invalidate(usize addr, usize len) noexcept -> Unit;
    static auto flush_line(usize addr) noexcept -> Unit;
};

/// A status return would be dropped by the wrapper, so the hook must return
/// `Unit`.
struct StatusFlush
{
    static auto flush(usize addr, usize len) noexcept -> int;
    static auto invalidate(usize addr, usize len) noexcept -> Unit;
    static auto flush_line(usize addr) noexcept -> Unit;
};

/// A range hook that only takes an address: the length is the half a driver
/// cannot omit.
struct WrongArity
{
    static auto flush(usize addr) noexcept -> Unit;
    static auto invalidate(usize addr, usize len) noexcept -> Unit;
    static auto flush_line(usize addr) noexcept -> Unit;
};

static_assert(CacheArch<FakeArch>,
              "the fake architecture is the shape the header asks for");
static_assert(!CacheArch<MissingFlush>, "a flush hook is required");
static_assert(!CacheArch<MissingInvalidate>, "an invalidate hook is required");
static_assert(!CacheArch<MissingFlushLine>, "the single-line form is required");
static_assert(!CacheArch<ThrowingFlush>, "a failing flush is refused");
static_assert(!CacheArch<StatusFlush>,
              "a hook that returns a status is refused");
static_assert(!CacheArch<WrongArity>,
              "the range hooks take an address and a length");
static_assert(!CacheArch<int>, "an integer is not an architecture");

/// The driver's hand-off for a device that reads: write back, then ring the
/// doorbell.
///
/// @param addr the first byte of the buffer
/// @param len the length of the buffer in bytes
auto hand_off_to_device(usize addr, usize len) -> void
{
    CacheMaintenance<FakeArch>::flush(addr, len);
    record('d', addr, len);  // the doorbell: the device may now read
}

/// The driver's completion path for a device that wrote: the device finished,
/// then read.
///
/// @param addr the first byte of the buffer
/// @param len the length of the buffer in bytes
auto reclaim_from_device(usize addr, usize len) -> void
{
    record('c', addr, len);  // the device finished writing
    CacheMaintenance<FakeArch>::invalidate(addr, len);
    record('r', addr, len);  // the CPU reads the device's bytes
}
}  // namespace

TEST_CASE("a buffer handed to the device is flushed before the device reads it")
{
    constexpr usize BUFFER{0x2000};
    constexpr usize LENGTH{512};
    reset_log();

    hand_off_to_device(BUFFER, LENGTH);

    REQUIRE(g_calls == 2);
    CHECK(g_log[0].kind == 'f');
    CHECK(g_log[1].kind == 'd');
    CHECK(g_log[0].addr == BUFFER);
    CHECK(g_log[0].len == LENGTH);
}

TEST_CASE("a buffer the device wrote is invalidated after the device finished")
{
    constexpr usize BUFFER{0x3000};
    constexpr usize LENGTH{64};
    reset_log();

    reclaim_from_device(BUFFER, LENGTH);

    REQUIRE(g_calls == 3);
    CHECK(g_log[0].kind == 'c');
    CHECK(g_log[1].kind == 'i');
    CHECK(g_log[2].kind == 'r');
    CHECK(g_log[1].addr == BUFFER);
    CHECK(g_log[1].len == LENGTH);
}

TEST_CASE("flush and invalidate are distinct calls on the same range")
{
    constexpr usize BUFFER{0x4000};
    constexpr usize LENGTH{128};
    reset_log();

    CacheMaintenance<FakeArch>::flush(BUFFER, LENGTH);
    CacheMaintenance<FakeArch>::invalidate(BUFFER, LENGTH);

    REQUIRE(g_calls == 2);
    CHECK(g_log[0].kind == 'f');
    CHECK(g_log[1].kind == 'i');
    CHECK(g_log[0].addr == g_log[1].addr);
    CHECK(g_log[0].len == g_log[1].len);
}

TEST_CASE("flush_line writes back one line and takes no length")
{
    constexpr usize LINE{0x5000};
    reset_log();

    CacheMaintenance<FakeArch>::flush_line(LINE);

    REQUIRE(g_calls == 1);
    CHECK(g_log[0].kind == 'l');
    CHECK(g_log[0].addr == LINE);
}
