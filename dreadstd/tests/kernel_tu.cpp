// The evidence probe: one translation unit that instantiates every public
// method, shared by four gates that have no ctest case.
//
// A header compiled at -fsyntax-only is not checked: a template body is only
// diagnosed where it is instantiated, so `check-floor` and `check-freestanding`
// prove inclusion and nothing more. This TU is the instantiation those gates
// lack, compiled under the kernel flag set.
//
// Every probe has external linkage on purpose. A `static` probe can be deleted
// by the optimizer, and a gate that counts instructions or stack bytes would
// then record zero and pass: the failure mode check-atomic-codegen already
// guards against. Probes are never called; they exist to be compiled, counted,
// and measured.
//
// `contract_violation` is deliberately absent: it traps, and a probe that
// cannot be called has nothing to measure that tests/test_contract.cpp does not
// already prove by running it.

#include <dreadstd/core/align.hpp>
#include <dreadstd/core/array.hpp>
#include <dreadstd/core/handle.hpp>
#include <dreadstd/core/narrow.hpp>
#include <dreadstd/core/nonzero.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/platform.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/ring.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/mm/mempool.hpp>
#include <dreadstd/mm/pool.hpp>
#include <dreadstd/sync/atomic.hpp>

using dreadstd::core::Array;
using dreadstd::sync::Atomic;
using dreadstd::core::Handle;
using dreadstd::core::i32;
using dreadstd::core::NonZero;
using dreadstd::core::NonZeroError;
using dreadstd::sync::Order;
using dreadstd::core::Result;
using dreadstd::core::RingBuffer;
using dreadstd::core::Span;
using dreadstd::core::u32;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreadstd::core::Unit;
using dreadstd::core::usize;

namespace
{
using dreadstd::mm::Mempool;
using dreadstd::mm::Pool;

/// A resource with a trivial shape, so the Handle probe measures Handle.
struct Frame
{
    u32 len;
};

void release_frame(Frame* f) noexcept
{
    f->len = 0;
}

/// A trivially storable payload for the Result accessors that need an object.
struct Point
{
    u32 x;
};

/// A payload with a trivial shape, so the Mempool probes measure the Mempool.
struct BulkSlot
{
    u32 value;
};

/// The free list the Mempool probes draw from: the shipped pool.
using BulkBacking = Pool<BulkSlot, 128>;

/// The Mempool the probes instantiate.
using BulkMempool = Mempool<BulkSlot, BulkBacking>;
}  // namespace

// --- no global constructors ------------------------------------------------
//
// Constant-initialized namespace-scope objects. Each type here has a constexpr
// constructor and trivial destruction, so no initializer and no exit-time
// registration may be emitted for any of them. Adding one that fails either
// condition turns `check-no-global-ctors` red, which is the Point.
//
// `Handle` is constinit-able and still forbidden here: its destructor is
// user-provided, so a namespace-scope Handle emits `.init_array` plus
// `__cxa_atexit` for a release a kernel can never run. That was measured, not
// assumed, and is the reason this gate asserts two properties rather than one.
constinit Span<u8> g_span{};
constinit NonZero<u32> g_nonzero{};
constinit Result<u32, NonZeroError> g_result{42u};
constinit Atomic<u64> g_atomic{};
constinit Unit g_unit{};

static_assert(!__is_trivially_destructible(Handle<Frame, release_frame>));
static_assert(__is_trivially_destructible(RingBuffer));

// --- align -----------------------------------------------------------------

extern "C" auto probe_is_power_of_two(u32 value) -> bool
{
    using dreadstd::core::is_power_of_two;

    return is_power_of_two(value);
}

extern "C" auto probe_align_up(usize value) -> usize
{
    using dreadstd::core::align_up;

    return align_up<64>(value);
}

extern "C" auto probe_align_down(usize value) -> usize
{
    using dreadstd::core::align_down;

    return align_down<64>(value);
}

extern "C" auto probe_is_aligned(usize value) -> bool
{
    using dreadstd::core::is_aligned;

    return is_aligned<64>(value);
}

extern "C" auto probe_bit_width(u64 value) -> u64
{
    using dreadstd::core::bit_width;

    return bit_width(value);
}

extern "C" auto probe_log2_floor(u64 value) -> u64
{
    using dreadstd::core::log2_floor;

    return log2_floor(value);
}

extern "C" auto probe_log2_ceil(u64 value) -> u64
{
    using dreadstd::core::log2_ceil;

    return log2_ceil(value);
}

extern "C" auto probe_checked_align_up(usize value) -> bool
{
    using dreadstd::core::checked_align_up;

    return checked_align_up<64>(value).has_value();
}

// --- narrow ----------------------------------------------------------------

extern "C" auto probe_narrow(i32 value) -> bool
{
    using dreadstd::core::narrow;

    return narrow<u8>(value).has_value();
}

extern "C" auto probe_narrow_cast(i32 value) -> u8
{
    using dreadstd::core::narrow_cast;

    return narrow_cast<u8>(value);
}

// --- nonzero ---------------------------------------------------------------

extern "C" auto probe_nonzero_default() -> u32
{
    return NonZero<u32>{}.get();
}

extern "C" auto probe_nonzero_get(u32 value) -> u32
{
    return NonZero<u32>{value}.get();
}

extern "C" auto probe_checked_nonzero(u32 value) -> bool
{
    using dreadstd::core::checked_nonzero;

    return checked_nonzero(value).has_value();
}

// --- nums ------------------------------------------------------------------

extern "C" auto probe_checked_add(u64 a, u64 b) -> bool
{
    using dreadstd::core::checked_add;

    return checked_add(a, b).has_value();
}

extern "C" auto probe_checked_sub(u64 a, u64 b) -> bool
{
    using dreadstd::core::checked_sub;

    return checked_sub(a, b).has_value();
}

extern "C" auto probe_checked_mul(u64 a, u64 b) -> bool
{
    using dreadstd::core::checked_mul;

    return checked_mul(a, b).has_value();
}

extern "C" auto probe_wrapping_add(u64 a, u64 b) -> u64
{
    using dreadstd::core::wrapping_add;

    return wrapping_add(a, b);
}

extern "C" auto probe_wrapping_sub(u64 a, u64 b) -> u64
{
    using dreadstd::core::wrapping_sub;

    return wrapping_sub(a, b);
}

extern "C" auto probe_wrapping_mul(u64 a, u64 b) -> u64
{
    using dreadstd::core::wrapping_mul;

    return wrapping_mul(a, b);
}

// --- result ----------------------------------------------------------------

extern "C" auto probe_result_ok(u32 value) -> u32
{
    return Result<u32, NonZeroError>::ok(value).value();
}

extern "C" auto probe_result_err(NonZeroError error) -> u8
{
    return static_cast<u8>(Result<u32, NonZeroError>::err(error).error());
}

extern "C" auto probe_result_has_value(Result<u32, NonZeroError> const& result)
    -> bool
{
    return result.has_value();
}

extern "C" auto probe_result_bool(Result<u32, NonZeroError> const& result)
    -> bool
{
    return static_cast<bool>(result);
}

extern "C" auto probe_result_deref(Result<u32, NonZeroError> const& result)
    -> u32
{
    return *result;
}

extern "C" auto probe_result_arrow(Result<Point, NonZeroError> const& result)
    -> u32
{
    return result->x;
}

extern "C" auto probe_result_value_or(Result<u32, NonZeroError> const& result,
                                      u32 fallback) -> u32
{
    return result.value_or(fallback);
}

// --- handle ----------------------------------------------------------------

extern "C" auto probe_handle_acquire(Frame* f) -> bool
{
    auto owned{Handle<Frame, release_frame>::acquire(f)};
    return static_cast<bool>(owned);
}

extern "C" auto probe_handle_release(Frame* f) -> Frame*
{
    auto owned{Handle<Frame, release_frame>::acquire(f)};
    return owned.release();
}

extern "C" auto probe_handle_get(Frame* f) -> Frame*
{
    auto const owned{Handle<Frame, release_frame>::acquire(f)};
    return owned.get();
}

extern "C" auto probe_handle_deref(Frame* f) -> u32
{
    auto const owned{Handle<Frame, release_frame>::acquire(f)};
    return (*owned).len;
}

extern "C" auto probe_handle_arrow(Frame* f) -> u32
{
    auto const owned{Handle<Frame, release_frame>::acquire(f)};
    return owned->len;
}

extern "C" auto probe_handle_move(Frame* f) -> u32
{
    auto owned{Handle<Frame, release_frame>::acquire(f)};
    auto moved{static_cast<Handle<Frame, release_frame>&&>(owned)};
    return moved->len;
}

extern "C" auto probe_handle_move_assign(Frame* a, Frame* b) -> u32
{
    auto owned{Handle<Frame, release_frame>::acquire(a)};
    auto other{Handle<Frame, release_frame>::acquire(b)};
    owned = static_cast<Handle<Frame, release_frame>&&>(other);
    return owned->len;
}

// --- span ------------------------------------------------------------------

extern "C" auto probe_span_data(u32* data, usize count) -> u32*
{
    return Span<u32>{data, count}.data();
}

extern "C" auto probe_span_size(u32* data, usize count) -> usize
{
    return Span<u32>{data, count}.size();
}

extern "C" auto probe_span_size_bytes(u32* data, usize count) -> usize
{
    return Span<u32>{data, count}.size_bytes();
}

extern "C" auto probe_span_empty(Span<u32> span) -> bool
{
    return span.empty();
}

extern "C" auto probe_span_index(Span<u32> span, usize index) -> u32
{
    return span[index];
}

extern "C" auto probe_span_first(Span<u32> span, usize count) -> usize
{
    return span.first(count).size();
}

extern "C" auto probe_span_subspan(Span<u32> span, usize offset, usize count)
    -> usize
{
    return span.subspan(offset, count).size();
}

extern "C" auto probe_span_begin(Span<u32> span) -> u32*
{
    return span.begin();
}

extern "C" auto probe_span_end(Span<u32> span) -> u32*
{
    return span.end();
}

extern "C" auto probe_span_array(u32 (&array)[4]) -> usize
{
    auto span{Span{array}};
    return span.size();
}

extern "C" auto probe_span_const(Span<u8> span) -> usize
{
    Span<u8 const> view{span};
    return view.size();
}

// --- atomic ----------------------------------------------------------------

extern "C" auto probe_atomic_load(Atomic<u64> const& value) -> u64
{
    return value.load(Order::Acquire);
}

extern "C" auto probe_atomic_store(Atomic<u64>& value, u64 next) -> void
{
    value.store(next, Order::Release);
}

extern "C" auto probe_atomic_exchange(Atomic<u64>& value, u64 next) -> u64
{
    return value.exchange(next, Order::AcqRel);
}

extern "C" auto probe_atomic_fetch_add(Atomic<u64>& value, u64 delta) -> u64
{
    return value.fetch_add(delta, Order::AcqRel);
}

extern "C" auto probe_atomic_fetch_sub(Atomic<u64>& value, u64 delta) -> u64
{
    return value.fetch_sub(delta, Order::AcqRel);
}

extern "C" auto probe_atomic_compare_exchange(Atomic<u64>& value, u64 expected,
                                              u64 desired) -> bool
{
    return value.compare_exchange(expected, desired, Order::AcqRel,
                                  Order::Acquire);
}

extern "C" auto probe_atomic_load_relaxed(Atomic<u64> const& value) -> u64
{
    return value.load_relaxed();
}

extern "C" auto probe_atomic_load_acquire(Atomic<u64> const& value) -> u64
{
    return value.load_acquire();
}

extern "C" auto probe_atomic_store_relaxed(Atomic<u64>& value, u64 next) -> void
{
    value.store_relaxed(next);
}

extern "C" auto probe_atomic_store_release(Atomic<u64>& value, u64 next) -> void
{
    value.store_release(next);
}

extern "C" auto probe_atomic_fetch_add_acq_rel(Atomic<u64>& value, u64 delta)
    -> u64
{
    return value.fetch_add_acq_rel(delta);
}

extern "C" auto probe_atomic_exchange_acq_rel(Atomic<u64>& value, u64 next)
    -> u64
{
    return value.exchange_acq_rel(next);
}

extern "C" auto probe_atomic_compare_exchange_acq_rel(Atomic<u64>& value,
                                                      u64 expected, u64 desired)
    -> bool
{
    return value.compare_exchange_acq_rel(expected, desired);
}

extern "C" auto probe_atomic_u8_wrap(Atomic<u8>& value) -> u8
{
    return value.fetch_add_acq_rel(1);
}

extern "C" auto probe_atomic_thread_fence() -> void
{
    using dreadstd::sync::atomic_thread_fence;

    atomic_thread_fence(Order::SeqCst);
}

extern "C" auto probe_atomic_signal_fence() -> void
{
    using dreadstd::sync::atomic_signal_fence;

    atomic_signal_fence(Order::AcqRel);
}

// --- ring ------------------------------------------------------------------

extern "C" auto probe_ring_construct(u8* storage, usize size) -> usize
{
    RingBuffer ring{
        Span<u8>{storage, size}
    };
    return ring.capacity();
}

extern "C" auto probe_ring_push(RingBuffer& ring, Span<u8 const> input) -> usize
{
    return ring.push(input);
}

extern "C" auto probe_ring_pop(RingBuffer& ring, Span<u8> output) -> usize
{
    return ring.pop(output);
}

extern "C" auto probe_ring_readable(RingBuffer const& ring) -> usize
{
    return ring.readable();
}

extern "C" auto probe_ring_writable(RingBuffer const& ring) -> usize
{
    return ring.writable();
}

extern "C" auto probe_ring_empty(RingBuffer const& ring) -> bool
{
    return ring.empty();
}

extern "C" auto probe_ring_full(RingBuffer const& ring) -> bool
{
    return ring.full();
}

extern "C" auto probe_ring_writable_span(RingBuffer& ring) -> usize
{
    return ring.writable_span().size();
}

extern "C" auto probe_ring_commit(RingBuffer& ring, usize count) -> void
{
    ring.commit(count);
}

extern "C" auto probe_ring_readable_span(RingBuffer& ring) -> usize
{
    return ring.readable_span().size();
}

extern "C" auto probe_ring_release(RingBuffer& ring, usize count) -> void
{
    ring.release(count);
}

// --- Mempool ---------------------------------------------------------------
//
// A bulk request fills a caller array with `k_bulk` pointers and reports how
// many it filled, so the probe measures the pop loop and the refill it can
// reach -- the two things a page operation or an out-of-line call would show up
// in as an instruction the budget never recorded.

extern "C" auto probe_mempool_get(BulkMempool& cache) -> usize
{
    BulkSlot* out[BulkMempool::k_bulk]{};
    auto const result{cache.get(Span<BulkSlot*>(out, BulkMempool::k_bulk))};
    return result.has_value() ? result.value() : 0;
}

extern "C" auto probe_mempool_put(BulkMempool& cache) -> void
{
    BulkSlot* const in[BulkMempool::k_bulk]{};
    cache.put(Span<BulkSlot* const>(in, BulkMempool::k_bulk));
}

// --- unit ------------------------------------------------------------------

extern "C" auto probe_unit_equal(Unit a, Unit b) -> bool
{
    return a == b;
}

// --- platform ---------------------------------------------------------------
//
// `dreadstd::core::platform::halt` is declared by the library and defined by
// the platform, like the `mem*` family. The probe TU is not a kernel, so it
// provides the definition itself: a stub that traps, so the symbol exists if
// anything in the TU comes to reference it. It is not a probe -- there is no
// `probe_` prefix and no budget, because a function that does not return has no
// instruction or stack figure worth recording.
[[noreturn]] auto dreadstd::core::platform::halt() noexcept -> Unit
{
    __builtin_trap();
}
