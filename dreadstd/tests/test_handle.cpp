// Tests for dreadstd::core::Handle -- unique ownership, no type-state.
//
// Ownership is structural: move-only, plus a destructor that releases whatever
// was not transferred. The property that matters is "released exactly once on
// every path", so the tests count releases rather than inspect internals.
//
// The misuse this cannot catch is stated in the header: a raw pointer obtained
// from get() or release() can outlive the Handle, and nothing here detects it.

// The doctest implementation -- and main -- lives in tests/test_contract.cpp,
// so this TU must not define it again.
#include <dreadstd/core/handle.hpp>

#include <cstdlib>
#include <type_traits>
#include <utility>

#include <doctest/doctest.h>
#include <sys/wait.h>
#include <unistd.h>

namespace
{
using dreadstd::core::Handle;

struct Resource
{
    int id;
};

// A disposer must be usable as a non-type template argument, so it is a free
// function, not a lambda. The counter is namespace-scope because Dispose takes
// only the resource: there is nowhere to thread test context through.
int releases{0};
Resource* last_released{nullptr};

void dispose(Resource* p) noexcept
{
    ++releases;
    last_released = p;
}

using res_handle = Handle<Resource, dispose>;

// A disposer that resets the very Handle being destroyed: the recycling pattern
// a pool slot uses, and the one that makes the order inside release_current
// observable. Declared before the alias below because a non-type template
// argument cannot name a function that does not exist yet.
void dispose_and_reset(Resource* p) noexcept;

using self_handle = Handle<Resource, dispose_and_reset>;

self_handle* self_target{nullptr};
int self_disposals{0};
Resource pool_slot{11};

void dispose_and_reset(Resource* p) noexcept
{
    (void)p;
    ++self_disposals;
    *self_target = self_handle{};
}

void reset()
{
    releases      = 0;
    last_released = nullptr;
}
}  // namespace

// ---------------------------------------------------------------------------
// The zero-overhead and ownership claims
// ---------------------------------------------------------------------------

static_assert(!std::is_copy_constructible_v<res_handle>,
              "there is never a second owner");
static_assert(!std::is_copy_assignable_v<res_handle>,
              "there is never a second owner");
static_assert(std::is_move_constructible_v<res_handle>,
              "ownership must be transferable");
static_assert(std::is_move_assignable_v<res_handle>,
              "ownership must be transferable");
static_assert(std::is_nothrow_move_constructible_v<res_handle>,
              "a move must not be able to fail");
static_assert(std::is_nothrow_move_assignable_v<res_handle>,
              "a move must not be able to fail");
static_assert(std::is_nothrow_destructible_v<res_handle>,
              "release must not throw");
static_assert(sizeof(res_handle) == sizeof(Resource*),
              "a Handle is exactly its pointer");

// ---------------------------------------------------------------------------
// Release happens, exactly once
// ---------------------------------------------------------------------------

TEST_CASE("the destructor releases a Handle that was never transferred")
{
    reset();
    Resource r{1};
    {
        auto h{res_handle::acquire(&r)};
        CHECK(h.get() == &r);
    }
    CHECK(releases == 1);
    CHECK(last_released == &r);
}

TEST_CASE("assigning an empty Handle disposes the old resource once")
{
    reset();
    Resource r{2};
    {
        auto h{res_handle::acquire(&r)};
        h = res_handle{};
        CHECK(releases == 1);
        CHECK_FALSE(static_cast<bool>(h));
    }
    CHECK(releases == 1);
}

TEST_CASE("release() gives ownership away and the destructor does nothing")
{
    reset();
    Resource r{3};
    {
        auto h{res_handle::acquire(&r)};
        Resource* const raw{h.release()};
        CHECK(raw == &r);
        CHECK_FALSE(static_cast<bool>(h));
        CHECK(releases == 0);
    }
    CHECK(releases == 0);
}

// ---------------------------------------------------------------------------
// Moves transfer, they do not duplicate
// ---------------------------------------------------------------------------

TEST_CASE("a move transfers ownership and the source releases nothing")
{
    reset();
    Resource r{4};
    {
        auto a{res_handle::acquire(&r)};
        auto b{std::move(a)};
        CHECK(b.get() == &r);
        CHECK(static_cast<bool>(b));
    }
    CHECK(releases == 1);
    CHECK(last_released == &r);
}

TEST_CASE("move assignment releases the target before adopting")
{
    reset();
    Resource r1{5};
    Resource r2{6};
    {
        auto a{res_handle::acquire(&r1)};
        auto b{res_handle::acquire(&r2)};
        a = std::move(b);
        CHECK(a.get() == &r2);
        CHECK(releases == 1);
        CHECK(last_released == &r1);
    }
    CHECK(releases == 2);
    CHECK(last_released == &r2);
}

TEST_CASE("self-move-assignment releases nothing")
{
    reset();
    Resource r{7};
    auto h{res_handle::acquire(&r)};
    auto& alias{h};
    h = std::move(alias);
    CHECK(h.get() == &r);
    CHECK(releases == 0);
}

TEST_CASE("swap exchanges ownership without releasing")
{
    reset();
    Resource r1{8};
    Resource r2{9};
    auto a{res_handle::acquire(&r1)};
    auto b{res_handle::acquire(&r2)};
    swap(a, b);
    CHECK(a.get() == &r2);
    CHECK(b.get() == &r1);
    CHECK(releases == 0);
}

// ---------------------------------------------------------------------------
// The empty state
// ---------------------------------------------------------------------------

TEST_CASE("an empty Handle owns nothing and destroys cleanly")
{
    reset();
    {
        res_handle h;
        CHECK(h.get() == nullptr);
        CHECK_FALSE(static_cast<bool>(h));
        CHECK(h.release() == nullptr);
    }
    CHECK(releases == 0);
}

TEST_CASE("operator-> reaches the owned resource")
{
    reset();
    Resource r{10};
    auto h{res_handle::acquire(&r)};
    CHECK(h->id == 10);
}

// ---------------------------------------------------------------------------
// Re-entrancy: the Handle is empty before Dispose can see it
// ---------------------------------------------------------------------------

TEST_CASE(
    "a disposer that resets the Handle it is disposing does not re-enter it")
{
    // THE regression test for the order inside release_current. With
    // "dispose, then clear", the reset below re-enters release_current while
    // `m_ptr` is still set, recursing until the stack ends -- a SIGSEGV, not a
    // double release. Clearing first makes the reset a no-op on an empty
    // Handle.
    //
    // Forked because the property is about the process surviving, and because
    // the failing case is a crash rather than a wrong value: an in-process
    // assertion would take the suite down with it.
    pid_t const pid{fork()};
    REQUIRE(pid >= 0);

    if (pid == 0)
    {
        self_disposals = 0;
        {
            auto h{self_handle::acquire(&pool_slot)};
            self_target = &h;
            h           = self_handle{};
            if (self_disposals != 1)
            {
                std::_Exit(1);
            }
        }
        std::_Exit(0);
    }

    int status{0};
    waitpid(pid, &status, 0);
    CHECK(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) == 0);
}
