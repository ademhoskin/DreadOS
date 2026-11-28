#pragma once

/// @file utility.hpp
/// @brief `move`, `forward`, `exchange`, and `swap`, without `<utility>`.
///
/// Four functions, written over language features only, so that `dreadstd` headers
/// need no standard library to exist. See `traits.hpp` for the same argument
/// about type traits.

#include <dreadstd/core/detail/traits.hpp>

namespace dreadstd::core::detail
{
/// Casts to an rvalue reference.
///
/// @tparam T the deduced type of the argument
/// @param value the object to move from
/// @return `value` as an rvalue
template<typename T>
[[nodiscard]] constexpr auto move(T&& value) noexcept -> remove_reference_t<T>&&
{
    return static_cast<remove_reference_t<T>&&>(value);
}

/// Forwards a parameter with its original value category.
///
/// @tparam T the deduced type of the argument
/// @param value the parameter to forward
/// @return `value` with its original value category
template<typename T>
[[nodiscard]] constexpr auto forward(remove_reference_t<T>& value) noexcept -> T&&
{
    return static_cast<T&&>(value);
}

/// Replaces `object` with `new_value` and returns the old value.
///
/// @tparam T the type of the object
/// @tparam U the type of the replacement
/// @param object the object to replace
/// @param new_value the value to store
/// @return the value `object` held before the call
template<typename T, typename U = T> constexpr auto exchange(T& object, U&& new_value) noexcept -> T
{
    T old  = move(object);
    object = forward<U>(new_value);
    return old;
}

/// Exchanges the values of two objects.
///
/// @tparam T the type of both objects
/// @param a the first object
/// @param b the second object
/// @note Marked `noexcept`: it is defined for trivially copyable types, where a
/// move cannot throw. It is not a general-purpose swap.
template<typename T> constexpr auto swap(T& a, T& b) noexcept -> void
{
    T temporary = move(a);
    a           = move(b);
    b           = move(temporary);
}
}  // namespace dreadstd::core::detail
