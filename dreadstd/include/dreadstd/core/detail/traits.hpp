#pragma once

/// @file traits.hpp
/// @brief The type traits this library needs, without `<type_traits>`.
///
/// `dreadstd` is the standard library a kernel is built against, so it cannot
/// depend on one; each trait is a compiler builtin or a language construct.
/// Keeping them here, rather than adding a standard include, is what lets
/// `just check-nostd` prove the headers need no standard library.

namespace dreadstd::core::detail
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

/// The table behind `is_integral_v`, consulted with qualifiers already removed.
///
/// A specialisation list rather than a builtin, for portability. `char` and
/// `bool` are included: callers that want them excluded state that separately
/// (see `Integer` in `nums.hpp`).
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

/// `T` is a built-in integral type.
///
/// Top-level const and volatile are ignored, as they are for the standard trait
/// this replaces: `is_integral_v<int const>` is true, because a const int is
/// still an int being asked about.
///
/// @tparam T the candidate type
template<typename T> inline constexpr bool is_integral_v = is_integral_base_v<remove_cv_t<T>>;

/// The signedness of an integral type, and `false` for everything else.
///
/// Split from the trait so that asking about a class type is a `false` rather
/// than a hard error, which generic callers rely on.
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
    /// `-1` converts to the maximum value in an unsigned type (modular
    /// arithmetic) and stays negative in a signed type.
    static constexpr bool value = (static_cast<T>(-1) > T{0});
};

/// The underlying type of an enumeration, and nothing for anything else.
///
/// The primary template has no `type`, so asking about a non-enum is a
/// substitution failure where the question is asked rather than a hard error
/// inside an instantiation, which generic callers rely on.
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

/// `T` cannot represent a negative value; `false` for every non-integer type.
///
/// `bool` answers true and the character types answer according to the target,
/// which is why `Integer` excludes them before this trait is consulted.
///
/// @tparam T the candidate type
template<typename T>
inline constexpr bool is_unsigned_v = IsUnsignedOf<remove_cv_t<T>, is_integral_v<T>>::value;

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
/// The builtin answers `true` for a cv-qualified enumeration, so no
/// `remove_cv_t` is needed here.
///
/// @tparam T the candidate type
template<typename T> inline constexpr bool is_enum_v = __is_enum(T);

/// The integer type an enumeration is represented as.
///
/// @tparam T an enumeration type
/// @note `underlying_type_t<int>` is ill-formed, as the standard trait is, and a
/// hard error when the argument is concrete. Inside a template it is a
/// substitution failure, so `requires { typename underlying_type_t<T>; }` answers
/// `false` for a non-enum rather than failing to compile.
template<typename T> using underlying_type_t = typename UnderlyingTypeOf<T, is_enum_v<T>>::type;
}  // namespace dreadstd::core::detail
