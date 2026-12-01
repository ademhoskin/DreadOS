// Tests for dreadstd's own type traits -- the ones that replace
// `<type_traits>`.
//
// The interesting failure here is silent: a row missing from the
// `is_integral_v` table does not break anything until a caller instantiates it,
// and then the error names the caller, not the trait. So every row is
// instantiated here, once each, and the table is read as a table.
//
// The compile-time assertions below are the whole test; there is no runtime
// half to keep in step with them.

#include <dreadstd/core/detail/traits.hpp>

#include <doctest/doctest.h>

using dreadstd::core::detail::is_default_constructible_v;
using dreadstd::core::detail::is_enum_v;
using dreadstd::core::detail::is_integral_v;
using dreadstd::core::detail::is_same_v;
using dreadstd::core::detail::is_trivially_copyable_v;
using dreadstd::core::detail::is_unsigned_v;
using dreadstd::core::detail::remove_cv_t;
using dreadstd::core::detail::remove_reference_t;
using dreadstd::core::detail::underlying_type_t;

namespace
{
/// A type that is not an integer and must answer every trait safely.
struct NotAnInteger
{
    int payload;
};

/// A type with no default constructor, for the constructibility trait.
struct NoDefault
{
    explicit NoDefault(int value) : payload(value)
    {
    }

    int payload;
};

/// A scoped enumeration with an unsigned underlying type: the flag-enum shape.
enum class Perm : unsigned
{
    read  = 1u << 0u,
    write = 1u << 1u
};

/// A scoped enumeration whose underlying type is signed. A flag enum has to
/// refuse it, so the trait has to report the signedness rather than assume
/// unsigned.
enum class SignedBits : int
{
    bit = 1
};

/// An unscoped enumeration with no fixed underlying type.
enum Plain
{
    plain_a,
    plain_b
};
}  // namespace

// ---------------------------------------------------------------------------
// is_integral_v: all sixteen built-in integer types, one row each
// ---------------------------------------------------------------------------

static_assert(is_integral_v<bool>, "bool is integral");
static_assert(is_integral_v<char>,
              "char is integral even when signedness is the target's");
static_assert(is_integral_v<signed char>, "signed char is integral");
static_assert(is_integral_v<unsigned char>, "unsigned char is integral");
static_assert(is_integral_v<wchar_t>, "wchar_t is integral");
static_assert(is_integral_v<char8_t>, "char8_t is integral");
static_assert(is_integral_v<char16_t>, "char16_t is integral");
static_assert(is_integral_v<char32_t>, "char32_t is integral");
static_assert(is_integral_v<short>, "short is integral");
static_assert(is_integral_v<unsigned short>, "unsigned short is integral");
static_assert(is_integral_v<int>, "int is integral");
static_assert(is_integral_v<unsigned int>, "unsigned int is integral");
static_assert(is_integral_v<long>, "long is integral");
static_assert(is_integral_v<unsigned long>, "unsigned long is integral");
static_assert(is_integral_v<long long>, "long long is integral");
static_assert(is_integral_v<unsigned long long>,
              "unsigned long long is integral, and the last row of the table");

// ---------------------------------------------------------------------------
// is_integral_v: what it refuses, and the qualifiers it ignores
// ---------------------------------------------------------------------------

static_assert(!is_integral_v<float>, "a floating-point type is not integral");
static_assert(!is_integral_v<double>, "a floating-point type is not integral");
static_assert(!is_integral_v<int*>, "a pointer is not integral");
static_assert(!is_integral_v<void>, "void is not integral");
static_assert(!is_integral_v<NotAnInteger>, "a class type is not integral");

// The standard spelling ignores top-level cv, and this replaces it: a caller
// asking about `int const` is asking about an int.
static_assert(is_integral_v<int const>, "top-level const is stripped");
static_assert(is_integral_v<int volatile>, "top-level volatile is stripped");
static_assert(is_integral_v<int const volatile>,
              "both qualifiers are stripped");
static_assert(!is_integral_v<int* const>,
              "the pointer, not the pointee, is stripped");

// ---------------------------------------------------------------------------
// is_unsigned_v: safe for every type, true only where it means something
// ---------------------------------------------------------------------------

static_assert(is_unsigned_v<unsigned int> &&
                  is_unsigned_v<unsigned char> &&
                  is_unsigned_v<unsigned long long>,
              "unsigned types answer true");
static_assert(is_unsigned_v<bool>,
              "bool is unsigned, which is why Integer excludes it");
static_assert(!is_unsigned_v<int> && !is_unsigned_v<long long>,
              "signed types answer false");
static_assert(is_unsigned_v<unsigned int const>, "top-level const is stripped");

// The trait this replaces is well formed for any type; so is this one. Asking
// about a class or a pointer must be a `false`, not a substitution failure in
// the middle of a generic helper.
static_assert(!is_unsigned_v<NotAnInteger>, "a class type is not unsigned");
static_assert(!is_unsigned_v<int*>, "a pointer is not unsigned");
static_assert(!is_unsigned_v<float>, "a floating-point type is not unsigned");

// ---------------------------------------------------------------------------
// is_same_v
// ---------------------------------------------------------------------------

static_assert(is_same_v<int, int>, "identical types are the same");
static_assert(!is_same_v<int, long>, "different types are not");
static_assert(!is_same_v<int, int const>, "const is part of the type here");
static_assert(is_same_v<NotAnInteger, NotAnInteger>,
              "class types compare like any other");

// ---------------------------------------------------------------------------
// remove_cv_t / remove_reference_t
// ---------------------------------------------------------------------------

static_assert(is_same_v<remove_cv_t<int const>, int>, "const removed");
static_assert(is_same_v<remove_cv_t<int volatile>, int>, "volatile removed");
static_assert(is_same_v<remove_cv_t<int const volatile>, int>, "both removed");
static_assert(is_same_v<remove_cv_t<int>, int>,
              "an unqualified type is unchanged");
static_assert(is_same_v<remove_cv_t<int* const>, int*>,
              "only the top level is removed");

static_assert(is_same_v<remove_reference_t<int&>, int>,
              "lvalue reference removed");
static_assert(is_same_v<remove_reference_t<int&&>, int>,
              "rvalue reference removed");
static_assert(is_same_v<remove_reference_t<int>, int>,
              "a value type is unchanged");
static_assert(is_same_v<remove_reference_t<int const&>, int const>,
              "removing a reference leaves the referred type alone");

// ---------------------------------------------------------------------------
// is_trivially_copyable_v / is_default_constructible_v
// ---------------------------------------------------------------------------

static_assert(is_trivially_copyable_v<int>, "an int is copied as bytes");
static_assert(is_trivially_copyable_v<NotAnInteger>,
              "an aggregate of an int is");
static_assert(is_trivially_copyable_v<int*>, "a pointer is");

static_assert(is_default_constructible_v<int>, "an int has a default value");
static_assert(is_default_constructible_v<NotAnInteger>,
              "an aggregate is default constructible");
static_assert(!is_default_constructible_v<NoDefault>,
              "a user-provided constructor hides it");
static_assert(!is_default_constructible_v<int&>, "a reference has no default");

// ---------------------------------------------------------------------------
// is_enum_v / underlying_type_t
// ---------------------------------------------------------------------------

static_assert(is_enum_v<Perm>, "a scoped enumeration is an enumeration");
static_assert(is_enum_v<Plain>, "so is an unscoped one");
static_assert(is_enum_v<Perm const>, "top-level const needs no stripping");
static_assert(is_enum_v<Perm volatile>, "nor does volatile");
static_assert(!is_enum_v<int>, "an integer is not an enumeration");
static_assert(!is_enum_v<NotAnInteger>, "a class type is not an enumeration");
static_assert(!is_enum_v<Perm*>, "nor is a pointer to one");
static_assert(!is_enum_v<void>, "nor void");

static_assert(is_same_v<underlying_type_t<Perm>, unsigned>,
              "the declared underlying type");
static_assert(is_same_v<underlying_type_t<Perm const>, unsigned>,
              "cv does not change it");
static_assert(is_same_v<underlying_type_t<SignedBits>, int>,
              "signed is reported as declared");
static_assert(
    is_same_v<underlying_type_t<Plain>, unsigned>,
    "an unscoped enumeration without a fixed type gets the compiler's pick");
static_assert(sizeof(underlying_type_t<Perm>) == sizeof(Perm),
              "no storage change");

// The pairing a flag-enum concept depends on: unsignedness is a property of the
// underlying type. The enumeration itself is not integral, so `is_unsigned_v`
// answers false for every enum, which is why the concept cannot consult the
// enum directly.
static_assert(is_unsigned_v<underlying_type_t<Perm>>, "an unsigned mask");
static_assert(!is_unsigned_v<underlying_type_t<SignedBits>>,
              "a signed mask is refused");
static_assert(!is_unsigned_v<Perm>, "the enumeration itself is never unsigned");

// The trait must be safe to ask about a non-enum where the question is asked. A
// `requires` expression is that place: an ill-formed underlying type there is a
// substitution failure, so the answer is false rather than an error the caller
// cannot guard against. This is the row that fails if `underlying_type_of`
// instantiates `__underlying_type` unconditionally.
template<typename T>
inline constexpr bool has_underlying_v{
    requires { typename underlying_type_t<T>; }};

static_assert(has_underlying_v<Perm>, "an enumeration has one");
static_assert(!has_underlying_v<int>,
              "an integer does not, and asking is not an error");
static_assert(!has_underlying_v<NotAnInteger>, "nor does a class type");
static_assert(!has_underlying_v<Perm*>, "nor a pointer");

TEST_CASE("the traits are constexpr values, not runtime functions")
{
    // A trait that stopped being usable in a constant expression would break
    // every `static_assert` above; this makes the requirement explicit.
    constexpr bool integral{is_integral_v<unsigned long long>};
    CHECK(integral);
    CHECK(is_unsigned_v<unsigned long long>);
    CHECK_FALSE(is_unsigned_v<NotAnInteger>);
    CHECK(is_enum_v<Perm>);
    CHECK(is_same_v<underlying_type_t<Perm>, unsigned>);
}
