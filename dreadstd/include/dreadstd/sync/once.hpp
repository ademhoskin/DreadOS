#pragma once

/// @file once.hpp
/// @brief Run a callable exactly once, with no allocation and no sleeping lock.
///
/// Double-checked initialisation over an `Atomic<u8>`: the first caller moves
/// the state `uninit -> running` with one compare-exchange, runs its callable,
/// and publishes `done` with a release store; later callers observe `done` and
/// return, and a caller that arrives while the winner runs spins until it
/// finishes and sees everything the winner wrote. The callable must be
/// `noexcept`, or a throwing one would leave the state `running` with no owner.
/// No allocation, no lock, no call except the callable; a winner may run in
/// interrupt context, but a loser spins, so it must not be the only progress
/// path on a core whose winner it interrupted.
///
/// @unc Re-entrance is not detected: a callable that calls `call_once` on
/// the same object, directly or through another thread, spins forever because
/// the state is already `running`. The callable is constrained to `noexcept`
/// but not to be side-effect-free or idempotent, and if it traps the state
/// stays `running` with no thread left to finish it. Nothing verifies that the
/// once object outlives the callable's captures, and no reset/restart exists: a
/// callable that needs to run again needs a different object. Exactly-one is
/// tested by ThreadSanitizer in `tests/tsan_sync.cpp`, not proved here, because
/// a wrong state machine can still pass a single-threaded test.

#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/detail/utility.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/sync/atomic.hpp>

namespace dreadstd::sync
{
using dreadstd::core::u8;
using dreadstd::core::Unit;
using dreadstd::core::detail::forward;
/// A one-shot initialisation flag.
///
/// Default-construct it before the threads that race to initialise start, then
/// pass it to each caller's `call_once`. The object owns no callable and no
/// state beyond one byte, so it is safe at namespace scope with no initializer.
class Once
{
public:
    /// An uninitialised once flag.
    constexpr Once() noexcept = default;

    /// Deleted: two once objects would each run their own callable.
    Once(Once const&) = delete;

    /// Deleted: see the copy constructor.
    auto operator=(Once const&) -> Once& = delete;

    /// Runs `callable` if no caller has run one yet, otherwise waits for the
    /// winner and returns.
    ///
    /// @tparam F the callable type; its `operator()` must be `noexcept`
    /// @param callable the initialisation to run; only the winning caller's
    /// callable is invoked
    /// @post the state is `done`, and everything `callable` wrote is visible to
    /// this call and to every later caller
    /// @note A losing caller does not invoke its own callable, so passing
    /// different callables to the same object is a caller error rather than a
    /// race this type can detect.
    template<typename F>
        requires requires(F& callable) {
            { callable() } noexcept;
        }
    auto call_once(F&& callable) noexcept -> Unit
    {
        u8 state{m_state.load_acquire()};
        if (state == k_done)
        {
            return Unit{};
        }

        if (state == k_uninit)
        {
            u8 expected{k_uninit};
            if (m_state.compare_exchange(expected, k_running, Order::AcqRel,
                                         Order::Acquire))
            {
                forward<F>(callable)();
                m_state.store(k_done, Order::Release);
                return Unit{};
            }
        }

        // Another caller won the compare-exchange. Wait for it to publish done;
        // the acquire load is the edge that makes its writes visible here.
        while (m_state.load_acquire() == k_running)
        {
        }
        return Unit{};
    }

    /// @return whether the callable has finished
    /// @note `false` means either no caller has started it or one is running
    /// now; the two are deliberately not distinguished.
    [[nodiscard]] auto is_done() const noexcept -> bool
    {
        return m_state.load_acquire() == k_done;
    }

private:
    static constexpr u8 k_uninit{0};   ///< no caller has won yet
    static constexpr u8 k_running{1};  ///< one caller is invoking its callable
    static constexpr u8 k_done{2};     ///< the callable finished

    Atomic<u8> m_state;  ///< the state machine; see the three constants above
};
}  // namespace dreadstd::sync
