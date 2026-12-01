// Zero-cost proof for atomics.
//
// With a *constant* ordering the compiler lowers the builtin to an instruction,
// even at -O0, so the object file has no undefined symbol. With a runtime
// ordering variable it cannot: it must emit the generic `__atomic_*` dispatcher
// (`__atomic_load_8`), which lives in libatomic and which a kernel cannot link.
//
// `just check-atomic-codegen` compiles this at -O0 freestanding and asserts
// three things: `nm -u` is empty, no `__atomic*` symbol exists at all, and the
// disassembly contains the lock-prefixed instructions rather than only calls.
// The negative half -- a non-constant order does reference the dispatcher -- is
// documented in atomic.hpp rather than gated, because a gate that asserts a
// symbol *exists* would be asserting a limitation is permanent.
//
// One probe per constant-order helper: a helper added without one is a helper
// whose codegen nobody checked.

#include <dreadstd/core/widths.hpp>
#include <dreadstd/sync/atomic.hpp>

using dreadstd::sync::Atomic;
using dreadstd::core::u64;

extern "C" auto probe_load_relaxed(Atomic<u64> const& value) -> u64
{
    return value.load_relaxed();
}

extern "C" auto probe_load_acquire(Atomic<u64> const& value) -> u64
{
    return value.load_acquire();
}

extern "C" auto probe_store_relaxed(Atomic<u64>& value, u64 next) -> void
{
    value.store_relaxed(next);
}

extern "C" auto probe_store_release(Atomic<u64>& value, u64 next) -> void
{
    value.store_release(next);
}

extern "C" auto probe_fetch_add(Atomic<u64>& value, u64 delta) -> u64
{
    return value.fetch_add_acq_rel(delta);
}

extern "C" auto probe_fetch_sub(Atomic<u64>& value, u64 delta) -> u64
{
    using dreadstd::sync::Order;
    return value.fetch_sub(delta, Order::AcqRel);
}

extern "C" auto probe_exchange(Atomic<u64>& value, u64 next) -> u64
{
    return value.exchange_acq_rel(next);
}

extern "C" auto probe_compare_exchange(Atomic<u64>& value, u64 expected,
                                       u64 desired) -> bool
{
    return value.compare_exchange_acq_rel(expected, desired);
}
