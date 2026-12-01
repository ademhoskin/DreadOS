// Tests for dreadstd::core::Result -- value-or-error with no allocation and no
// throwing.
//
// The interesting properties are compile-time facts (layout, triviality, the
// constraint) and one runtime property that cannot be observed in-process: a
// trap. The trap tests fork, because "the process does not survive" is the
// assertion.

#include <dreadstd/core/result.hpp>
#include <dreadstd/core/unit.hpp>

#include <cstdint>
#include <cstdlib>
#include <string>
#include <type_traits>

#include "death.hpp"
#include <doctest/doctest.h>

using dreadstd::core::Result;
using dreadstd::core::Unit;

namespace
{
enum class Err : uint8_t
{
    oom,
    full
};

/// Detects whether `Result<T, E>` is instantiable at all, which is how the
/// `requires` clause is tested without a compile-fail harness.
template<typename T, typename E>
concept IsResult = requires { typename Result<T, E>; };

/// A fallible operation written the way the library writes them.
constexpr auto add_checked(int a, int b) -> Result<int, Err>
{
    int r{};
    if (__builtin_add_overflow(a, b, &r))
    {
        return Result<int, Err>::err(Err::oom);
    }
    return r;
}

using R = Result<int, Err>;
}  // namespace

// ---------------------------------------------------------------------------
// Compile-time facts: layout, triviality, the constraint
// ---------------------------------------------------------------------------

// The tag must be free: a u64 payload that already carries 8 bytes of alignment
// has room for a one-byte state.
static_assert(sizeof(Result<std::uint64_t, Err>) == 16,
              "the tag costs nothing");
static_assert(sizeof(Result<std::uint32_t, Err>) == 8, "the tag costs nothing");

// No destructor is what makes the type memcpy-able and literal. If this fails,
// someone added a member with a destructor and the constexpr guarantees are
// gone.
static_assert(std::is_trivially_copyable_v<R>,
              "a Result must stay memcpy-able");
static_assert(std::is_trivially_destructible_v<R>, "no destructor");

// The constraint rejects anything that is not trivially copyable, on both
// sides.
static_assert(IsResult<int, Err>);
static_assert(!IsResult<std::string, Err>, "T must be trivially copyable");
static_assert(!IsResult<int, std::string>, "E must be trivially copyable");

// Both arms always exist, so both must be default constructible. This is the
// price of storing them without a union: the inactive arm still holds an
// object.
struct NoDefault
{
    NoDefault() = delete;
    explicit NoDefault(int v) : x(v)
    {
    }
    int x;
};
static_assert(std::is_trivially_copyable_v<NoDefault>);
static_assert(!IsResult<NoDefault, Err>, "T must be default constructible");

// The whole point of the representation: overflow checks are compile-time
// facts.
static_assert(*add_checked(2, 3) == 5);
static_assert(add_checked(2, 3).has_value());
static_assert(!add_checked(0x7FFFFFFF, 1).has_value());
static_assert(add_checked(0x7FFFFFFF, 1).error() == Err::oom);
static_assert(add_checked(0x7FFFFFFF, 1).value_or(-1) == -1);

// ---------------------------------------------------------------------------
// Unit: the value-less success
// ---------------------------------------------------------------------------

static_assert(sizeof(Unit) == 1, "an empty success value costs one byte");
static_assert(std::is_trivially_copyable_v<Unit>);

TEST_CASE("Result<Unit, E> is a value-less success with the same interface")
{
    using U = Result<Unit, Err>;

    constexpr U ok_result{Unit{}};
    CHECK(ok_result.has_value());
    CHECK(static_cast<bool>(ok_result));
    CHECK(*ok_result == Unit{});
    CHECK(ok_result.value_or(Unit{}) == Unit{});

    constexpr U err_result{U::err(Err::full)};
    CHECK_FALSE(err_result.has_value());
    CHECK(err_result.error() == Err::full);
}

// ---------------------------------------------------------------------------
// Value state
// ---------------------------------------------------------------------------

TEST_CASE("ok() and err() construct without an implicit conversion")
{
    constexpr R named{R::ok(7)};
    CHECK(named.has_value());
    CHECK(*named == 7);
    static_assert(*R::ok(7) == 7);
}

TEST_CASE("a value result reports, dereferences, and widens")
{
    constexpr R r{42};
    CHECK(r.has_value());
    CHECK(static_cast<bool>(r));
    CHECK(*r == 42);
    CHECK(r.value() == 42);
    CHECK(r.value_or(0) == 42);
}

TEST_CASE("operator-> reaches the payload")
{
    struct Frame
    {
        int len;
    };

    auto const r{Result<Frame, Err>{Frame{.len = 7}}};
    CHECK(r->len == 7);
    CHECK(r.operator->()->len == 7);
}

// ---------------------------------------------------------------------------
// Error state
// ---------------------------------------------------------------------------

TEST_CASE("an error result reports and yields its error")
{
    constexpr R r{R::err(Err::full)};
    CHECK_FALSE(r.has_value());
    CHECK_FALSE(static_cast<bool>(r));
    CHECK(r.error() == Err::full);
    CHECK(r.value_or(99) == 99);
}

// ---------------------------------------------------------------------------
// The representation is really just bytes
// ---------------------------------------------------------------------------

TEST_CASE("a Result copies as a plain value")
{
    constexpr R original{R::err(Err::oom)};
    R const copy{original};  // trivial copy constructor
    CHECK(copy.error() == Err::oom);

    R assigned{3};
    assigned = original;  // trivial assignment
    CHECK(assigned.error() == Err::oom);
}

// ---------------------------------------------------------------------------
// Traps: checked accessors on the wrong arm
// ---------------------------------------------------------------------------

TEST_CASE("value() on an error traps")
{
    // Without the trap this reads the error arm as an int: silent corruption.
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            auto const r{R::err(Err::oom)};
            (void)r.value();
        }));
}

TEST_CASE("error() on a value traps")
{
    CHECK(dreadstd_test::dies_by_signal(
        []() -> void
        {
            auto const r{R{1}};
            (void)r.error();
        }));
}

TEST_CASE("the checked accessors do not trap on the right arm")
{
    CHECK_FALSE(dreadstd_test::dies_by_signal(
        []() -> void
        {
            auto const r{R{5}};
            (void)r.value();
        }));
    CHECK_FALSE(dreadstd_test::dies_by_signal(
        []() -> void
        {
            auto const r{R::err(Err::oom)};
            (void)r.error();
        }));
}

// ---------------------------------------------------------------------------
// Propagation: the two shapes, and why there are two
// ---------------------------------------------------------------------------

namespace
{
constexpr auto checked_scale(int value, int factor) -> Result<int, Err>
{
    int product{};
    if (__builtin_mul_overflow(value, factor, &product))
    {
        return Result<int, Err>::err(Err::full);
    }
    return product;
}

constexpr auto checked_increment(int value) -> Result<int, Err>
{
    int sum{};
    if (__builtin_add_overflow(value, 1, &sum))
    {
        return Result<int, Err>::err(Err::oom);
    }
    return sum;
}

constexpr auto checked_scale_identity(int value) -> Result<int, Err>
{
    return checked_scale(value, 1);
}

/// Three fallible steps chained without a branch at each one.
constexpr auto chained(int start) -> Result<int, Err>
{
    return checked_scale(start, 3)
        .and_then(checked_increment)
        .and_then(checked_scale_identity);
}
}  // namespace

static_assert(*chained(7) == 22, "7 * 3 + 1, each step propagated");
static_assert(!chained(0x40000000).has_value(),
              "the middle step overflows and the chain stops");
static_assert(chained(0x40000000).error() == Err::full,
              "and the first error is the one reported");

// `transform` maps the value and leaves the error arm alone, still constexpr.
static_assert(*Result<int, Err>{5}.transform([](int v) -> int
                                             { return v * 2; }) == 10);
static_assert(!Result<int, Err>::err(Err::oom)
                   .transform([](int v) -> int { return v * 2; })
                   .has_value());

TEST_CASE("DREADSTD_TRY propagates at run time")
{
    // The macro is a statement expression, so it is the runtime spelling; the
    // constexpr spelling is and_then/transform, proven above by static_assert.
    auto const three_calls{[](int a, int b, int c) -> R
                           {
                               int const x{DREADSTD_TRY(checked_scale(a, b))};
                               // DREADSTD_TRY yields the value, not the result,
                               // so the transform chains inside it rather than
                               // on it.
                               return DREADSTD_TRY(
                                   checked_increment(x).transform(
                                       [c](int y) -> int { return y + c; }));
                           }};

    CHECK(*three_calls(2, 3, 4) == 11);
    CHECK_FALSE(three_calls(0x40000000, 4, 0).has_value());
    CHECK(three_calls(0x40000000, 4, 0).error() == Err::full);
}
