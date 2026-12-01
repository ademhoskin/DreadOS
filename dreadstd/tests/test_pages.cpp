// Tests for dreadstd::mm::pages -- the contract a kernel's physical page
// allocator satisfies.
//
// There is no allocator here to test: the header is a concept and the semantics
// that go with it. So the positive evidence is a fake source -- one that
// records every call, hands frames out of a fixed pool and puts them back --
// driven through the concept, and the negative evidence is the concept itself,
// asked whether it rejects a type that is missing a member or has the wrong
// shape. Like `IrqArch` in tests/test_irq.cpp, a passing test can never prove
// that a compiler refuses a call, so the refusals are
// `static_assert(!PageSource<...>)` rather than a compile-fail TU.
//
// The fake's counters are the assertion surface: what a caller asked for and
// what it gave back is all this contract can observe.

#include <dreadstd/core/result.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/mm/addr.hpp>
#include <dreadstd/mm/pages.hpp>

#include <doctest/doctest.h>

using dreadstd::mm::PAGE_SIZE;
using dreadstd::mm::PageError;
using dreadstd::mm::PageSource;

namespace
{
using dreadstd::mm::PhysAddr;
using dreadstd::core::Result;
using dreadstd::core::u64;
using dreadstd::core::Unit;
using dreadstd::core::usize;

/// How many frames the fake starts with.
constexpr usize FAKE_FRAMES{8};

/// The first frame's address: a multiple of `PAGE_SIZE`, so a returned address
/// that is aligned proves the fake did not invent the alignment.
constexpr u64 FAKE_BASE{0x20'0000};

/// The largest count whose size in bytes is still representable, which is the
/// other half of `PageError::InvalidCount`.
constexpr usize FAKE_MAX_COUNT{static_cast<usize>(~u64{} / PAGE_SIZE)};

/// A page source that hands frames out of a fixed run and records every call.
///
/// Deliberately the shape the concept demands and nothing more: two members,
/// both `noexcept`, one returning `Result<PhysAddr, PageError>` and one
/// returning `Unit`. It is not an allocator -- it never touches memory beyond
/// bumping an address and counting frames -- it is a witness that the contract
/// is satisfiable.
struct FakePageSource
{
    usize frames{FAKE_FRAMES};  ///< how many frames are still free
    u64 next{FAKE_BASE};        ///< the next frame's address
    usize allocs{0};            ///< how many times `alloc_pages` was called
    usize frees{0};             ///< how many times `free_pages` was called
    u64 freed_at{0};            ///< the address the last `free_pages` was given
    usize freed_count{0};       ///< the count the last `free_pages` was given

    /// Hands out `count` contiguous frames, or says why not.
    ///
    /// @param count the number of pages wanted
    /// @return the first frame's address, or the reason none was handed out
    [[nodiscard]] auto alloc_pages(usize count) noexcept
        -> Result<PhysAddr, PageError>
    {
        ++allocs;
        if (count == 0 || count > FAKE_MAX_COUNT)
        {
            return Result<PhysAddr, PageError>::err(PageError::InvalidCount);
        }
        if (count > frames)
        {
            return Result<PhysAddr, PageError>::err(PageError::OutOfMemory);
        }
        u64 const address{next};
        frames -= count;
        next   += static_cast<u64>(count * PAGE_SIZE);
        return Result<PhysAddr, PageError>::ok(PhysAddr::from_u64(address));
    }

    /// Takes `count` frames back.
    ///
    /// @param address the first frame, as `alloc_pages` returned it
    /// @param count the number of frames
    auto free_pages(PhysAddr address, usize count) noexcept -> Unit
    {
        ++frees;
        freed_at     = address.to_u64();
        freed_count  = count;
        frames      += count;
        return Unit{};
    }
};

/// A source with no `alloc_pages`: nothing to allocate with.
struct OnlyFree
{
    auto free_pages(PhysAddr, usize) noexcept -> Unit
    {
        return Unit{};
    }
};

/// A source with no `free_pages`: frames would leak.
struct OnlyAlloc
{
    [[nodiscard]] auto alloc_pages(usize) noexcept
        -> Result<PhysAddr, PageError>
    {
        return Result<PhysAddr, PageError>::ok(PhysAddr::from_u64(FAKE_BASE));
    }
};

/// A source that returns the address unwrapped: the caller cannot see "no
/// memory" at all.
struct BareAddress
{
    [[nodiscard]] auto alloc_pages(usize) noexcept -> PhysAddr
    {
        return PhysAddr::from_u64(FAKE_BASE);
    }

    auto free_pages(PhysAddr, usize) noexcept -> Unit
    {
        return Unit{};
    }
};

/// A source whose error arm is the wrong type.
struct WrongError
{
    [[nodiscard]] auto alloc_pages(usize) noexcept -> Result<PhysAddr, u64>
    {
        return Result<PhysAddr, u64>::ok(PhysAddr::from_u64(FAKE_BASE));
    }

    auto free_pages(PhysAddr, usize) noexcept -> Unit
    {
        return Unit{};
    }
};

/// A source that can throw its way out instead of reporting, which a kernel
/// cannot use and `-fno-exceptions` would not compile anyway.
struct ThrowingAlloc
{
    [[nodiscard]] auto alloc_pages(usize) -> Result<PhysAddr, PageError>
    {
        return Result<PhysAddr, PageError>::ok(PhysAddr::from_u64(FAKE_BASE));
    }

    auto free_pages(PhysAddr, usize) noexcept -> Unit
    {
        return Unit{};
    }
};

/// A source whose `free_pages` reports a failure the caller could do nothing
/// with.
struct FussyFree
{
    [[nodiscard]] auto alloc_pages(usize) noexcept
        -> Result<PhysAddr, PageError>
    {
        return Result<PhysAddr, PageError>::ok(PhysAddr::from_u64(FAKE_BASE));
    }

    auto free_pages(PhysAddr, usize) noexcept -> bool
    {
        return true;
    }
};

/// A source that allocates but forgets to take frames back.
struct AllocOnlyFreeMissing
{
    [[nodiscard]] auto alloc_pages(usize) noexcept
        -> Result<PhysAddr, PageError>
    {
        return Result<PhysAddr, PageError>::ok(PhysAddr::from_u64(FAKE_BASE));
    }
};

/// Uses the concept as a constraint, which is the only way it is meant to be
/// used: everything below compiles only because `fake_page_source` satisfies
/// it.
///
/// @tparam P a page source
/// @param source the source to allocate from
/// @return one frame, or the source's error
template<PageSource P>
auto take_one_frame(P& source) -> Result<PhysAddr, PageError>
{
    return source.alloc_pages(1);
}
}  // namespace

// ---------------------------------------------------------------------------
// The contract's shape
// ---------------------------------------------------------------------------

// The fake satisfies the concept, and it is the only positive evidence there
// is: a source that satisfies it can be called through a template constrained
// by it.
static_assert(PageSource<FakePageSource>,
              "the two documented members are enough");

// The page size and the error's size are layout claims, and `tests/layout.cpp`
// owns those: `PAGE_SIZE == 4096` and a one-byte `PageError` are asserted under
// the layout gate, not here.

// Every one of the refusals below is a shape the contract rejects, and each of
// them is also a plausible mistake: forgetting a member, dropping the `Result`,
// widening the error arm, and letting the call throw.
static_assert(!PageSource<OnlyFree>, "no alloc_pages, no source");
static_assert(!PageSource<OnlyAlloc>, "no free_pages, frames leak");
static_assert(!PageSource<AllocOnlyFreeMissing>,
              "same hole, with a wording that reads legal");
static_assert(!PageSource<BareAddress>,
              "an address alone cannot spell failure");
static_assert(!PageSource<WrongError>, "the error arm is exactly PageError");
static_assert(!PageSource<ThrowingAlloc>,
              "allocation failure is the Result's job");
static_assert(!PageSource<FussyFree>,
              "free_pages returns Unit: there is no failure to report");
static_assert(!PageSource<int>, "an integer is not a page source");

// ---------------------------------------------------------------------------
// Satisfying the contract
// ---------------------------------------------------------------------------

TEST_CASE(
    "a source satisfying the concept allocates page-aligned contiguous frames")
{
    FakePageSource source;

    auto const first{take_one_frame(source)};
    REQUIRE(first.has_value());
    CHECK(first->to_u64() == FAKE_BASE);
    CHECK(first->to_u64() % PAGE_SIZE == 0);
    CHECK(source.allocs == 1);

    auto const run{source.alloc_pages(3)};
    REQUIRE(run.has_value());
    CHECK(run->to_u64() == FAKE_BASE + PAGE_SIZE);
    CHECK(run->to_u64() % PAGE_SIZE == 0);
    CHECK(source.allocs == 2);
}

TEST_CASE("allocating more frames than the source has reports OutOfMemory")
{
    FakePageSource source;

    auto const everything{source.alloc_pages(FAKE_FRAMES)};
    REQUIRE(everything.has_value());

    auto const past_the_end{source.alloc_pages(1)};
    REQUIRE_FALSE(past_the_end.has_value());
    CHECK(past_the_end.error() == PageError::OutOfMemory);
}

TEST_CASE(
    "a count of zero or one whose size is unrepresentable reports InvalidCount")
{
    FakePageSource source;

    auto const zero{source.alloc_pages(0)};
    REQUIRE_FALSE(zero.has_value());
    CHECK(zero.error() == PageError::InvalidCount);

    auto const absurd{source.alloc_pages(FAKE_MAX_COUNT + 1)};
    REQUIRE_FALSE(absurd.has_value());
    CHECK(absurd.error() == PageError::InvalidCount);
}

TEST_CASE("freeing returns the frames the allocation took")
{
    FakePageSource source;

    auto const run{source.alloc_pages(2)};
    REQUIRE(run.has_value());
    CHECK(source.frames == FAKE_FRAMES - 2);

    source.free_pages(*run, 2);
    CHECK(source.frees == 1);
    CHECK(source.freed_at == run->to_u64());
    CHECK(source.freed_count == 2);
    CHECK(source.frames == FAKE_FRAMES);

    // The frames are usable again: exhaustion is a count, not a lost run.
    auto const again{source.alloc_pages(FAKE_FRAMES)};
    REQUIRE(again.has_value());
}

TEST_CASE("the address a source returns is the one it is given back")
{
    FakePageSource source;

    auto const run{source.alloc_pages(1)};
    REQUIRE(run.has_value());
    source.free_pages(*run, 1);

    CHECK(source.freed_at == run->to_u64());
    CHECK(source.freed_count == 1);
}
