#pragma once

/// @file traits.hpp
/// @brief The type traits this library needs, without `<type_traits>`.
///
/// `dreadstd` is meant to be the standard library a kernel is built against, so it
/// cannot depend on one that already exists. Everything here is either a
/// compiler builtin or a language construct:
///
/// - `__is_trivially_copyable` is a builtin on clang and gcc.
/// - `is_same` and `is_integral` are written as specialisations, because gcc has
///   no `__is_integral` and a specialisation list is portable where a builtin is
///   not.
/// - default constructibility is asked as a `requires` expression, which is
///   language, not library.
///
/// Adding a trait here is cheaper than adding an include everywhere, and it
/// keeps `just check-nostd` able to prove the headers need no standard library.

namespace dreadstd
{
/// `A` and `B` are the same type.
///
/// @tparam A the first type
/// @tparam B the second type
template<typename A, typename B> inline constexpr bool is_same_v = false;

/// @tparam A the type compared with itself
template<typename A> inline constexpr bool is_same_v<A, A> = true;

/// Removes top-level const and volatile.
///
/// @tparam T the type to strip
template<typename T> struct RemoveCv
{
    using type = T;  ///< `T` unchanged
};

/// @tparam T a const-qualified type
template<typename T> struct RemoveCv<T const>
{
    using type = T;  ///< without const
};

/// @tparam T a volatile-qualified type
template<typename T> struct RemoveCv<T volatile>
{
    using type = T;  ///< without volatile
};

/// @tparam T a const volatile-qualified type
template<typename T> struct RemoveCv<T const volatile>
{
    using type = T;  ///< without either qualifier
};

/// @tparam T the type to strip
template<typename T> using remove_cv_t = typename RemoveCv<T>::type;

/// Removes a reference from a type.
///
/// @tparam T the type to strip
template<typename T> struct RemoveReference
{
    using type = T;  ///< `T` unchanged
};

/// @tparam T an lvalue reference type
template<typename T> struct RemoveReference<T&>
{
    using type = T;  ///< the referred type
};

/// @tparam T an rvalue reference type
template<typename T> struct RemoveReference<T&&>
{
    using type = T;  ///< the referred type
};

/// @tparam T the type to strip
template<typename T> using remove_reference_t = typename RemoveReference<T>::type;

namespace detail
{
/// The table behind `is_integral_v`, consulted with qualifiers already removed.
///
/// A specialisation list rather than `__is_integral`, which clang provides and
/// gcc does not. Deliberately excludes nothing: `char` and `bool` are integral,
/// and callers that want them gone state that separately (see `Integer` in
/// `nums.hpp`).
///
/// @tparam T a type with no top-level const or volatile
template<typename T> inline constexpr bool is_integral_base_v = false;

template<> inline constexpr bool is_integral_base_v<bool>               = true;
template<> inline constexpr bool is_integral_base_v<char>               = true;
template<> inline constexpr bool is_integral_base_v<signed char>        = true;
template<> inline constexpr bool is_integral_base_v<unsigned char>      = true;
template<> inline constexpr bool is_integral_base_v<wchar_t>            = true;
template<> inline constexpr bool is_integral_base_v<char8_t>            = true;
template<> inline constexpr bool is_integral_base_v<char16_t>           = true;
template<> inline constexpr bool is_integral_base_v<char32_t>           = true;
template<> inline constexpr bool is_integral_base_v<short>              = true;
template<> inline constexpr bool is_integral_base_v<unsigned short>     = true;
template<> inline constexpr bool is_integral_base_v<int>                = true;
template<> inline constexpr bool is_integral_base_v<unsigned int>       = true;
template<> inline constexpr bool is_integral_base_v<long>               = true;
template<> inline constexpr bool is_integral_base_v<unsigned long>      = true;
template<> inline constexpr bool is_integral_base_v<long long>          = true;
template<> inline constexpr bool is_integral_base_v<unsigned long long> = true;
}  // namespace detail

/// `T` is a built-in integral type.
///
/// Top-level const and volatile are ignored, as they are for the standard trait
/// this replaces: `is_integral_v<int const>` is true, because a const int is
/// still an int being asked about.
///
/// @tparam T the candidate type
template<typename T>
inline constexpr bool is_integral_v = detail::is_integral_base_v<remove_cv_t<T>>;

namespace detail
{
/// The signedness of an integral type, and `false` for everything else.
///
/// Split from the trait so that asking about a class type is a `false` rather
/// than an error: `UnsignedInteger` consults `is_integral_v` first, but a caller
/// may not, and an ill-formed `is_unsigned_v<SomeClass>` would be a landmine in
/// generic code.
///
/// @tparam T the candidate type
/// @tparam IsIntegral whether `T` is integral, which selects the specialisation
template<typename T, bool IsIntegral> struct IsUnsignedOf
{
    /// `T` is not an integer, so it is not unsigned.
    static constexpr bool value = false;
};

/// @tparam T a built-in integral type
template<typename T> struct IsUnsignedOf<T, true>
{
    /// Converting `-1` to an unsigned type yields its maximum value, because
    /// unsigned arithmetic is modular, so the result compares greater than
    /// zero; a signed type keeps `-1` and compares less.
    static constexpr bool value = (static_cast<T>(-1) > T{0});
};

/// The underlying type of an enumeration, and nothing for anything else.
///
/// The primary template has no `type`, so asking about a non-enum is a
/// substitution failure where the question is asked rather than a hard error
/// inside an instantiation -- the same split `is_unsigned_of` makes, and for the
/// same reason: the trait is reached from generic code that cannot prove its
/// argument is an enumeration.
///
/// @tparam T the candidate type
/// @tparam IsEnum whether `T` is an enumeration, which selects the
/// specialisation
template<typename T, bool IsEnum> struct UnderlyingTypeOf
{
};

/// @tparam T an enumeration type
template<typename T> struct UnderlyingTypeOf<T, true>
{
    using type = __underlying_type(T);  ///< the integer type `T` is represented as
};
}  // namespace detail

/// `T` cannot represent a negative value; `false` for every non-integer type.
///
/// `bool` answers true and the character types answer according to the target,
/// which is why `Integer` excludes them before this trait is consulted.
///
/// @tparam T the candidate type
template<typename T>
inline constexpr bool is_unsigned_v = detail::IsUnsignedOf<remove_cv_t<T>, is_integral_v<T>>::value;

/// `T` can be copied byte for byte, with no hidden state and no destructor.
///
/// @tparam T the candidate type
template<typename T> inline constexpr bool is_trivially_copyable_v = __is_trivially_copyable(T);

/// `T` can be default constructed.
///
/// @tparam T the candidate type
template<typename T> inline constexpr bool is_default_constructible_v = requires { T{}; };

/// `T` is an enumeration type.
///
/// Unlike `is_integral_v`, no `remove_cv_t` is needed: the builtin already
/// answers `true` for a cv-qualified enumeration, and `__underlying_type`
/// accepts it too, so both traits agree at `Perm const` without stripping.
///
/// @tparam T the candidate type
template<typename T> inline constexpr bool is_enum_v = __is_enum(T);

/// The integer type an enumeration is represented as.
///
/// @tparam T an enumeration type
/// @note `underlying_type_t<int>` is ill-formed, as the standard trait is, and it
/// is a hard error when the argument is concrete. Inside a template the same
/// expression is a substitution failure instead: `requires { typename
/// underlying_type_t<T>; }` answers `false` for a non-enum `T` rather than failing
/// to compile, which is what lets `FlagEnum` refuse a non-enum.
template<typename T>
using underlying_type_t = typename detail::UnderlyingTypeOf<T, is_enum_v<T>>::type;
}  // namespace dreadstd
