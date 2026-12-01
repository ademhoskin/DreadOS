// ThreadSanitizer litmus for RingBuffer.
//
// The doctest suite cannot catch a downgraded memory ordering on this host:
// x86-64 is TSO, so `Relaxed` and `Acquire`/`Release` compile to the same
// instructions and the bytes still arrive intact. TSAN tracks happens-before
// instead of the ISA, and the ring's bytes are ordered *only* through the index
// pairs -- so when a `Release` store or an `Acquire` load becomes `Relaxed`,
// the buffer accesses lose their edge and TSAN reports the race.
//
// Both datapath shapes run: the copying pair (`push`/`pop`) and the zero-copy
// pair (`writable_span`/`commit`, `readable_span`/`release`). They carry the
// same edges but publish through different functions, so each is a separate
// chance for a `Release` to be downgraded unnoticed.
//
// This is the one gate available on x86 that can fail for that mutation. It is
// a separate binary from the doctest suite because TSAN needs its own runtime
// and its own build.
//
// Standalone: its own main, no doctest.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/ring.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

#include <cstdio>
#include <thread>

using dreadstd::core::RingBuffer;
using dreadstd::core::Span;
using dreadstd::core::u8;

namespace
{
using dreadstd::core::Array;
using dreadstd::core::usize;

inline constexpr usize CAPACITY{1024};
inline constexpr usize TOTAL{1u << 20u};
inline constexpr usize CHUNK{64};

alignas(64) Array<u8, CAPACITY> g_storage{};
alignas(64) Array<u8, CAPACITY> g_borrow_storage{};

auto producer(RingBuffer& ring) -> void
{
    usize sent{0};
    usize seq{0};
    while (sent < TOTAL)
    {
        Array<u8, CHUNK> batch{};
        usize const count{(TOTAL - sent) < CHUNK ? (TOTAL - sent) : CHUNK};
        for (usize index{0}; index < count; ++index)
        {
            batch[index] = static_cast<u8>(seq + index);
        }

        usize const accepted{ring.push(Span<u8 const>(batch.data(), count))};
        sent += accepted;
        seq  += accepted;
        if (accepted == 0)
        {
            std::this_thread::yield();
        }
    }
}

auto consumer(RingBuffer& ring) -> bool
{
    usize received{0};
    while (received < TOTAL)
    {
        Array<u8, CHUNK> batch{};
        usize const got{ring.pop(Span<u8>(batch.data(), CHUNK))};
        for (usize index{0}; index < got; ++index)
        {
            if (batch[index] != static_cast<u8>(received + index))
            {
                std::printf(
                    "MISMATCH at byte %zu: got %u, expected %u\n",
                    received + index, static_cast<unsigned>(batch[index]),
                    static_cast<unsigned>(static_cast<u8>(received + index)));
                return false;
            }
        }
        received += got;
        if (got == 0)
        {
            std::this_thread::yield();
        }
    }
    return true;
}

// The zero-copy pair: the producer writes straight into the borrowed run and
// publishes with `commit`, the consumer reads the borrowed run and frees it
// with `release`. The bytes are ordered only by the index pair, exactly as in
// `push`/`pop`, but through different functions.
auto borrow_producer(RingBuffer& ring) -> void
{
    usize sent{0};
    usize seq{0};
    while (sent < TOTAL)
    {
        Span<u8> run{ring.writable_span()};
        usize const room{TOTAL - sent};
        usize const count{run.size() < room ? run.size() : room};
        for (usize index{0}; index < count; ++index)
        {
            run[index] = static_cast<u8>(seq + index);
        }

        ring.commit(count);
        sent += count;
        seq  += count;
        if (count == 0)
        {
            std::this_thread::yield();
        }
    }
}

auto borrow_consumer(RingBuffer& ring) -> bool
{
    usize received{0};
    while (received < TOTAL)
    {
        Span<u8> run{ring.readable_span()};
        for (usize index{0}; index < run.size(); ++index)
        {
            if (run[index] != static_cast<u8>(received + index))
            {
                std::printf(
                    "MISMATCH at byte %zu: got %u, expected %u\n",
                    received + index, static_cast<unsigned>(run[index]),
                    static_cast<unsigned>(static_cast<u8>(received + index)));
                return false;
            }
        }

        usize const count{run.size()};
        ring.release(count);
        received += count;
        if (count == 0)
        {
            std::this_thread::yield();
        }
    }
    return true;
}

/// Runs one producer/consumer pair to completion.
///
/// @param ring the ring both threads use
/// @param write the producer body
/// @param read the consumer body, returning whether the bytes arrived in order
/// @return whether the consumer saw every byte in order
/// @note Defined before `main` because its parameters name `RingBuffer` only:
/// the function pointers keep the two pairs in one place.
auto run_pair(RingBuffer& ring, void (*write)(RingBuffer&),
              bool (*read)(RingBuffer&)) -> bool
{
    bool intact{true};
    std::thread writer([&] -> void { write(ring); });
    std::thread reader([&] -> void { intact = read(ring); });
    writer.join();
    reader.join();
    return intact;
}
}  // namespace

auto main() -> int
{
    RingBuffer copy_ring{Span<u8>(g_storage.data(), CAPACITY)};
    RingBuffer borrow_ring{Span<u8>(g_borrow_storage.data(), CAPACITY)};

    bool const copied{run_pair(copy_ring, producer, consumer)};
    bool const borrowed{
        run_pair(borrow_ring, borrow_producer, borrow_consumer)};

    if (!copied || !borrowed)
    {
        std::printf("tsan ring: FAILED\n");
        return 1;
    }
    std::printf(
        "tsan ring: %zu bytes transferred in order, copy and borrow paths\n",
        static_cast<size_t>(TOTAL));
    return 0;
}
