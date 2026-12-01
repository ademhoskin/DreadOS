// Tests for dreadstd::mm::arena -- a bump allocator over caller storage.
//
// Written from the header's contract, not from its implementation: every case
// below is a sentence from the @file block or a member's @post turned into an
// assertion. The arena hands out `Span<u8>`, so a test can compare the returned
// pointers and write through them; nothing here constructs an object.
//
// The storage is `alignas(4096)` on purpose. The header aligns the cursor,
// which is an offset into the span, so an absolute alignment claim only holds
// when the span's own first byte is aligned at least as strictly as the
// strictest request
// -- the alignment test below would otherwise be asserting the base's
// alignment, not the arena's rounding.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/mm/arena.hpp>

#include <doctest/doctest.h>

using dreadstd::mm::Arena;
using dreadstd::mm::ArenaError;
using dreadstd::core::Array;
using dreadstd::core::Span;
using dreadstd::core::u8;
using dreadstd::core::usize;

namespace
{
/// Large enough that every alignment case below -- up to a 4 KiB boundary --
/// has room for its allocations plus the padding each one spends.
constexpr usize ARENA_STORAGE{32'768};

/// The strictest alignment any case asks for, so the buffer's own alignment
/// cannot be what makes a returned pointer aligned.
constexpr usize STRICTEST_ALIGN{4096};

alignas(STRICTEST_ALIGN) Array<u8, ARENA_STORAGE> g_storage{};

/// A fresh arena over the whole buffer.
auto fresh_arena() -> Arena
{
    return Arena{Span<u8>(g_storage.data(), ARENA_STORAGE)};
}

/// @param pointer the address to test
/// @param align a nonzero power of two
/// @return whether `pointer` is a multiple of `align`
auto aligned_to(u8 const* pointer, usize align) -> bool
{
    return (reinterpret_cast<usize>(pointer) & (align - 1)) == 0;
}

/// Alignments the header must refuse: zero and five non-powers-of-two.
constexpr usize NOT_A_POWER_OF_TWO[]{0, 3, 5, 6, 100, 4095};

/// Alignments it must accept, and the widest one the storage is declared for.
constexpr usize A_POWER_OF_TWO[]{1, 2, 4, 4096};

/// @param pointer the address to measure from
/// @param base the span's first byte
/// @return how far into the storage `pointer` sits
auto offset_from(u8 const* base, u8 const* pointer) -> usize
{
    return static_cast<usize>(pointer - base);
}

/// @param span the block an allocation returned
/// @param base the first byte of the storage the arena was built over
/// @param size how many bytes that storage holds
/// @return whether every byte of `span` lies inside `[base, base + size)`
auto within_storage(Span<u8> const& span, u8 const* base, usize size) -> bool
{
    if (span.empty())
    {
        return true;
    }
    usize const start{reinterpret_cast<usize>(span.data())};
    usize const first{reinterpret_cast<usize>(base)};
    if (start < first)
    {
        return false;
    }
    usize const offset{start - first};
    return offset <= size && span.size() <= size - offset;
}
}  // namespace

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------

// A cursor and a view: the arena owns no storage, so it costs the same as the
// view it was built from. `tests/layout.cpp` pins the same claim under the
// layout gate.
static_assert(sizeof(Arena) == sizeof(Span<u8>) + sizeof(usize),
              "an arena is its storage view plus a cursor");
static_assert(sizeof(Arena) == 3 * sizeof(usize), "which is three words");
static_assert(alignof(Arena) == alignof(usize), "no surprise alignment");

// ---------------------------------------------------------------------------
// Accounting
// ---------------------------------------------------------------------------

TEST_CASE("a fresh arena has handed out nothing and reports its whole capacity")
{
    Arena a{fresh_arena()};

    CHECK(a.capacity() == ARENA_STORAGE);
    CHECK(a.used() == 0);
    CHECK(a.remaining() == ARENA_STORAGE);
}

TEST_CASE("alloc moves the cursor by exactly the number of bytes handed out")
{
    Arena a{fresh_arena()};

    auto const first{a.alloc(16, 1)};
    REQUIRE(first.has_value());
    CHECK(first->size() == 16);
    CHECK(a.used() == 16);
    CHECK(a.remaining() == ARENA_STORAGE - 16);

    auto const second{a.alloc(8, 1)};
    REQUIRE(second.has_value());
    CHECK(a.used() == 24);
    CHECK(a.remaining() == ARENA_STORAGE - 24);
}

TEST_CASE("the arena hands out its whole capacity and then reports exhaustion")
{
    Arena a{fresh_arena()};

    auto const all{a.alloc(ARENA_STORAGE, 1)};
    REQUIRE(all.has_value());
    CHECK(all->size() == ARENA_STORAGE);
    CHECK(a.used() == ARENA_STORAGE);
    CHECK(a.remaining() == 0);

    auto const past_the_end{a.alloc(1, 1)};
    REQUIRE_FALSE(past_the_end.has_value());
    CHECK(past_the_end.error() == ArenaError::Exhausted);
}

// ---------------------------------------------------------------------------
// Alignment
// ---------------------------------------------------------------------------

TEST_CASE("every power-of-two alignment up to a page is honoured")
{
    for (usize align{1}; align <= STRICTEST_ALIGN; align *= 2)
    {
        Arena a{fresh_arena()};
        u8 const* const storage{g_storage.data()};

        for (usize allocation{0}; allocation < 3; ++allocation)
        {
            auto const block{a.alloc(8, align)};
            REQUIRE(block.has_value());
            CHECK(block->size() == 8);
            CHECK(aligned_to(block->data(), align));
            CHECK(offset_from(storage, block->data()) % align == 0);
        }
        CHECK(a.used() <= ARENA_STORAGE);
    }
}

TEST_CASE("the alignment padding before a block is spent, not reclaimed")
{
    Arena a{fresh_arena()};

    auto const first{a.alloc(1, 64)};
    REQUIRE(first.has_value());
    // The cursor starts at offset zero, which is already a multiple of 64, so
    // the first block needs no padding and the cursor is one byte in.
    CHECK(a.used() == 1);

    auto const second{a.alloc(1, 64)};
    REQUIRE(second.has_value());
    CHECK(offset_from(first->data(), second->data()) == 64);
    CHECK(a.used() == 1 + 63 + 1);
}

TEST_CASE("a later allocation starts where the previous one ended")
{
    Arena a{fresh_arena()};

    auto const first{a.alloc(10, 1)};
    REQUIRE(first.has_value());
    auto const second{a.alloc(10, 1)};
    REQUIRE(second.has_value());

    CHECK(offset_from(first->data(), second->data()) == 10);
}

TEST_CASE(
    "the alignment is an offset, so a misaligned base gives a misaligned span")
{
    // The header says the cursor is rounded, not the address. Handing it a base
    // one byte into the buffer makes that visible: the offset is a multiple of
    // 64 and the address keeps the base's misalignment.
    usize constexpr ROOM{256};
    Arena a{Span<u8>(g_storage.data() + 1, ROOM)};

    auto const block{a.alloc(8, 64)};
    REQUIRE(block.has_value());
    CHECK(offset_from(g_storage.data() + 1, block->data()) == 0);
    CHECK_FALSE(aligned_to(block->data(), 64));
}

// ---------------------------------------------------------------------------
// Failure
// ---------------------------------------------------------------------------

TEST_CASE(
    "a failed allocation leaves the cursor and the remaining bytes untouched")
{
    Arena a{fresh_arena()};

    auto const first{a.alloc(16, 1)};
    REQUIRE(first.has_value());
    usize const used_before{a.used()};
    usize const remaining_before{a.remaining()};

    auto const too_large{a.alloc(ARENA_STORAGE, 1)};
    REQUIRE_FALSE(too_large.has_value());
    CHECK(too_large.error() == ArenaError::Exhausted);
    CHECK(a.used() == used_before);
    CHECK(a.remaining() == remaining_before);

    // The refusal reserved nothing, so the rest of the buffer is still there.
    auto const rest{a.alloc(remaining_before, 1)};
    REQUIRE(rest.has_value());
    CHECK(offset_from(first->data(), rest->data()) == 16);
    CHECK(a.remaining() == 0);
}

TEST_CASE("an aligned request spends padding before it checks the payload fits")
{
    // One byte in, seven remain. An 8-aligned request must spend all seven on
    // padding, leaving nothing for the payload, so it cannot fit even though
    // seven bytes are nominally free.
    alignas(8) Array<u8, 8> buffer{};
    Arena a{Span<u8>(buffer.data(), sizeof(buffer))};

    auto const first{a.alloc(1, 1)};
    REQUIRE(first.has_value());
    CHECK(a.used() == 1);
    CHECK(a.remaining() == 7);

    auto const refused{a.alloc(1, 8)};
    if (refused.has_value())
    {
        // If the capacity check under-counts the padding, the request slips
        // through and the span starts past the last byte the arena owns.
        CHECK(within_storage(*refused, buffer.data(), sizeof(buffer)));
    }
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error() == ArenaError::Exhausted);
    CHECK(a.used() == 1);
    CHECK(a.remaining() == 7);
}

TEST_CASE(
    "aligned allocations that fill the arena leave no room for a final request")
{
    // 1 + (7 padding + 7 payload) = 15 of 16 bytes. One byte is free, but
    // reaching the next 8-byte boundary from offset 15 costs that byte of
    // padding and leaves none for the payload, so the request must be refused
    // rather than return a span whose first byte is the end of the storage.
    alignas(8) Array<u8, 16> buffer{};
    Arena a{Span<u8>(buffer.data(), sizeof(buffer))};

    auto const first{a.alloc(1, 1)};
    REQUIRE(first.has_value());
    auto const second{a.alloc(7, 8)};
    REQUIRE(second.has_value());
    CHECK(within_storage(*second, buffer.data(), sizeof(buffer)));
    CHECK(a.used() == 15);
    CHECK(a.remaining() == 1);

    auto const refused{a.alloc(1, 8)};
    if (refused.has_value())
    {
        CHECK(within_storage(*refused, buffer.data(), sizeof(buffer)));
    }
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error() == ArenaError::Exhausted);
    CHECK(a.used() == 15);
}

TEST_CASE("a non-power-of-two alignment is refused instead of masked")
{
    Arena a{fresh_arena()};

    for (usize align : NOT_A_POWER_OF_TWO)
    {
        auto const refused{a.alloc(8, align)};
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.error() == ArenaError::InvalidAlignment);
        CHECK(a.used() == 0);
    }

    for (usize align : A_POWER_OF_TWO)
    {
        auto const accepted{a.alloc(8, align)};
        REQUIRE(accepted.has_value());
        CHECK(aligned_to(accepted->data(), align));
        a.reset();
    }
}

TEST_CASE("an alignment the capacity cannot reach is reported as exhaustion")
{
    Array<u8, 64> buffer{};
    Arena a{Span<u8>(buffer.data(), sizeof(buffer))};

    // From offset zero a 128-byte alignment needs no padding, so it succeeds
    // even though the buffer is 64 bytes: padding is the only cost, not the
    // alignment.
    auto const first{a.alloc(8, 128)};
    REQUIRE(first.has_value());
    CHECK(a.used() == 8);

    // With the cursor past zero the padding no longer fits, and that is the
    // same answer as any other request that does not fit.
    auto const block{a.alloc(8, 128)};
    REQUIRE_FALSE(block.has_value());
    CHECK(block.error() == ArenaError::Exhausted);
    CHECK(a.used() == 8);
}

TEST_CASE("an arena over no storage hands out nothing")
{
    Arena const empty{Span<u8>{}};

    CHECK(empty.capacity() == 0);
    CHECK(empty.remaining() == 0);

    Arena writable{Span<u8>{}};
    auto const refused{writable.alloc(1, 1)};
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error() == ArenaError::Exhausted);
    CHECK(writable.used() == 0);
}

// ---------------------------------------------------------------------------
// A zero-size request
// ---------------------------------------------------------------------------

TEST_CASE("a zero-size request reserves nothing and cannot fail")
{
    Arena a{fresh_arena()};

    auto const nothing{a.alloc(0, 4096)};
    REQUIRE(nothing.has_value());
    CHECK(nothing->empty());
    CHECK(nothing->size() == 0);
    CHECK(nothing->data() == nullptr);
    CHECK(a.used() == 0);
    CHECK(a.remaining() == ARENA_STORAGE);

    // A second one says the same thing: a request that reserves nothing has no
    // cursor movement to repeat.
    auto const again{a.alloc(0, 64)};
    REQUIRE(again.has_value());
    CHECK(again->empty());
    CHECK(a.used() == 0);

    // The alignment is validated first, because a `3` is a caller's bug whether
    // or not any bytes were asked for.
    auto const bad_align{a.alloc(0, 3)};
    REQUIRE_FALSE(bad_align.has_value());
    CHECK(bad_align.error() == ArenaError::InvalidAlignment);
    CHECK(a.used() == 0);

    // Nor does it fail when the arena is full, because there is nothing to fit.
    auto const all{a.alloc(ARENA_STORAGE, 1)};
    REQUIRE(all.has_value());
    auto const nothing_when_full{a.alloc(0, 64)};
    REQUIRE(nothing_when_full.has_value());
    CHECK(nothing_when_full->empty());
    CHECK(a.used() == ARENA_STORAGE);
}

// ---------------------------------------------------------------------------
// Reset
// ---------------------------------------------------------------------------

TEST_CASE("reset restores the whole capacity and the first address comes back")
{
    Arena a{fresh_arena()};

    auto const first{a.alloc(100, 16)};
    REQUIRE(first.has_value());
    auto const second{a.alloc(100, 16)};
    REQUIRE(second.has_value());
    CHECK(a.used() > 0);

    a.reset();
    CHECK(a.used() == 0);
    CHECK(a.remaining() == a.capacity());

    auto const after_reset{a.alloc(100, 16)};
    REQUIRE(after_reset.has_value());
    CHECK(after_reset->data() == first->data());
    CHECK(after_reset->size() == first->size());
}

// ---------------------------------------------------------------------------
// The bytes are usable
// ---------------------------------------------------------------------------

TEST_CASE("live spans never overlap and every byte in them is writable")
{
    Arena a{fresh_arena()};

    constexpr usize BLOCK{32};
    constexpr usize COUNT{4};
    Array<Span<u8>, COUNT> blocks{};

    for (usize index{0}; index < COUNT; ++index)
    {
        auto const block{a.alloc(BLOCK, 8)};
        REQUIRE(block.has_value());
        blocks[index] = *block;
        for (usize byte{0}; byte < BLOCK; ++byte)
        {
            blocks[index][byte] = static_cast<u8>(index * BLOCK + byte + 1);
        }
    }

    for (usize index{0}; index < COUNT; ++index)
    {
        for (usize byte{0}; byte < BLOCK; ++byte)
        {
            CHECK(blocks[index][byte] ==
                  static_cast<u8>(index * BLOCK + byte + 1));
        }
        if (index + 1 < COUNT)
        {
            CHECK(offset_from(blocks[index].data(), blocks[index + 1].data()) >=
                  BLOCK);
        }
    }
}

// ---------------------------------------------------------------------------
// Constant evaluation
// ---------------------------------------------------------------------------

namespace
{
/// The allocator is `constexpr` where it computes, which is what makes an
/// alignment or exhaustion assertion a `static_assert` rather than a runtime
/// check.
constexpr auto used_after_one_aligned_block() -> usize
{
    Array<u8, 64> buffer{};
    Arena a{Span<u8>(buffer.data(), sizeof(buffer))};
    auto const block{a.alloc(8, 8)};
    return block.has_value() ? a.used() : usize{1};
}

constexpr auto an_oversized_request_changes_nothing() -> bool
{
    Array<u8, 8> buffer{};
    Arena a{Span<u8>(buffer.data(), sizeof(buffer))};
    auto const block{a.alloc(9, 1)};
    return !block.has_value() &&
           block.error() == ArenaError::Exhausted &&
           a.used() == 0;
}
}  // namespace

static_assert(used_after_one_aligned_block() == 8,
              "an aligned block from offset zero costs itself");
static_assert(an_oversized_request_changes_nothing(),
              "a refused request leaves the cursor alone");
