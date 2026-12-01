#pragma once

/// @file result.hpp
/// @brief A value or an error, never both, never allocated, never thrown.
///
/// `Result<T, E>` is the library's only fallible return type, replacing the
/// sentinel, the out-parameter plus `bool`, and the `-errno` convention, each
/// of which lets the error be ignored silently.
///
/// **What it costs:** both arms and a tag (`value` at 0, `error` at the next
/// `alignof(E)`, the one-byte tag), rounded to `max(alignof(T), alignof(E))`.
/// That is `sizeof(T) + sizeof(E) + 1`, padded, not the sum: `Result<u8, u64>`
/// is 24 bytes, `Result<u64, u8>` is 16, and a wide `E` beside a narrow `T`
/// costs that padding.
///
/// **Why not a union:** it needs placement new to start an arm's lifetime,
/// which in a constant expression is allowed only for `std::construct_at`, a
/// standard header this library must not depend on; storing both arms costs
/// nothing for scalar payloads.
///
/// **What it does not do:** it owns nothing, so `T` and `E` must be trivially
/// copyable (no destructor, still constant-evaluable) and default
/// constructible, since the inactive arm exists; ownership is `Result<T*, E>`
/// wrapped at the call site.
///
/// **Failure:** `value()` on an error and `error()` on a value trap through
/// `contract_violation()`, because a trap with a PC beats reading the inactive
/// arm as the requested type.
///
/// @unc Forgetting to look. `[[nodiscard]]` on each function rejects a
/// discarded result, but nothing rejects `if (!r)` followed by `*r`:
/// `operator*` is deliberately unchecked and is the fast path for callers who
/// have already decided.

#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/detail/utility.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
using dreadstd::core::detail::is_default_constructible_v;
using dreadstd::core::detail::forward;
using dreadstd::core::detail::is_trivially_copyable_v;
/// Which arm of a `Result` is live.
enum class ResultState : u8
{
    Ok,   ///< the value arm is live
    Err,  ///< the error arm is live
};

/// A type this library can store inertly: built without lifetime management and
/// copied as bytes.
///
/// `Result` keeps both arms live instead of using a union, so its payload must
/// be default constructible before it is used. Default construction need not be
/// trivial: `NonZero`'s constructor is user-provided (it stores `1`), and a
/// `NonZero` payload has to work.
///
/// `Result` itself is not default constructible (a result has no meaningful
/// empty state), so `Result<Result<T, E>, E>` is not storable. Flatten the
/// error into one enum rather than nesting the result.
///
/// @tparam T the type to check
template<typename T>
concept TriviallyStorable =
    is_trivially_copyable_v<T> && is_default_constructible_v<T>;

namespace detail
{
/// The size `Result<T, E>` is documented to have: both arms in declaration
/// order, each on its own alignment, plus the one-byte tag, rounded up to the
/// stricter arm alignment.
///
/// This is the formula the class asserts at class scope, written here because
/// the class itself is incomplete where the assertion sits.
///
/// @tparam T the success type
/// @tparam E the error type
/// @return the documented size in bytes
/// @note `ResultState` is one byte with alignment 1, so the tag never adds
/// padding; only the arms' alignment does.
template<typename T, typename E>
constexpr auto result_size() noexcept -> __SIZE_TYPE__
{
    constexpr __SIZE_TYPE__ error_offset{
        (sizeof(T) + alignof(E) - 1) / alignof(E) * alignof(E),
    };
    constexpr __SIZE_TYPE__ payload{error_offset + sizeof(E) + 1};
    constexpr __SIZE_TYPE__ strictest{
        alignof(T) > alignof(E) ? alignof(T) : alignof(E),
    };
    return (payload + strictest - 1) / strictest * strictest;
}
}  // namespace detail

/// A value or an error, never both.
///
/// @tparam T the success type; must be trivially copyable
/// @tparam E the error type; must be trivially copyable
///
/// @invariant `m_stored.state` names which arm is meaningful: `m_stored.value`
/// when `Ok`, `m_stored.error` when `Err`. The other arm holds a
/// default-constructed object that must not be read.
///
/// @note Not an aggregate: both arms and the tag are private, so the invariant
/// that only one is meaningful cannot be broken from outside. A `struct` would
/// promise that every member is always valid, which is exactly what this is
/// not.
template<TriviallyStorable T, TriviallyStorable E> class [[nodiscard]] Result
{
public:
    /// Success. Implicit on purpose: `return 42;` from a function returning
    /// `Result<int, E>` should read like returning a value.
    ///
    /// @param value the success value
    /// @post `has_value()` is true
    constexpr Result(T value) noexcept : m_stored{value, E{}, ResultState::Ok}
    {
    }

    /// Success, named. The implicit constructor covers `return value;`; this is
    /// the spelling that reads symmetrically with `err()` where a result is
    /// built inside an expression.
    ///
    /// @param value the success value
    /// @return a `Result` holding `value`
    /// @post `has_value()` is true
    [[nodiscard]] static constexpr auto ok(T value) noexcept -> Result
    {
        return Result(value);
    }

    /// Failure. Explicit, because a failure spelled like a value is how errors
    /// get dropped.
    ///
    /// @param error the error value
    /// @return a `Result` holding `error`
    /// @post `has_value()` is false
    [[nodiscard]] static constexpr auto err(E error) noexcept -> Result
    {
        return Result(error, ErrorTag{});
    }

    /// @return whether this holds a value rather than an error
    [[nodiscard]] constexpr auto has_value() const noexcept -> bool
    {
        return m_stored.state == ResultState::Ok;
    }

    /// @return `has_value()`, for `if (r)` at a call site
    [[nodiscard]] constexpr explicit operator bool() const noexcept
    {
        return has_value();
    }

    /// Unchecked access to the value. This is the fast path.
    ///
    /// @return the success value
    /// @pre `has_value()` is true
    /// @warning No check and no branch: reading this on an error result is
    /// undefined behaviour. Use `value()` unless the branch has already been
    /// taken.
    [[nodiscard]] constexpr auto operator*() const noexcept -> T const&
    {
        return m_stored.value;
    }

    /// @return a pointer to the success value; it must not be dereferenced if
    /// this is an error
    /// @pre `has_value()` is true
    [[nodiscard]] constexpr auto operator->() const noexcept -> T const*
    {
        return &m_stored.value;
    }

    /// Checked access to the value.
    ///
    /// @return the success value
    /// @pre `has_value()` is true
    /// @note Traps through `contract_violation()` if this holds an error.
    [[nodiscard]] constexpr auto value() const noexcept -> T const&
    {
        if (!has_value())
        {
            contract_violation();
        }
        return m_stored.value;
    }

    /// Checked access to the error.
    ///
    /// @return the error value
    /// @pre `has_value()` is false
    /// @note Traps through `contract_violation()` if this holds a value. Named
    /// `error()` rather than `get_error()` so it mirrors `value()`.
    [[nodiscard]] constexpr auto error() const noexcept -> E const&
    {
        if (has_value())
        {
            contract_violation();
        }
        return m_stored.error;
    }

    /// @param fallback the value to return when this holds an error
    /// @return the success value, or `fallback`
    /// @note Never traps; the error is discarded, which is why this is a
    /// deliberate call rather than an implicit conversion.
    [[nodiscard]] constexpr auto value_or(T fallback) const noexcept -> T
    {
        return has_value() ? m_stored.value : fallback;
    }

    /// Chains a second fallible step.
    ///
    /// @tparam F a callable taking `T` and returning a `Result<U, E>`
    /// @param f the step to run when this holds a value
    /// @return `f(value())` when this holds a value, otherwise this result's
    /// error, so an error propagates through a chain without a branch at each
    /// step
    /// @note `constexpr`, unlike `DREADSTD_TRY`: this is the propagation form
    /// that works in a constant expression, which is why both exist.
    template<typename F>
    [[nodiscard]] constexpr auto and_then(F&& f) const noexcept
    {
        using Next = decltype(forward<F>(f)(m_stored.value));
        if (has_value())
        {
            return static_cast<Next>(forward<F>(f)(m_stored.value));
        }
        return Next::err(m_stored.error);
    }

    /// Maps the success value, leaving the error arm untouched.
    ///
    /// @tparam F a callable taking `T` and returning a `U`
    /// @param f the transformation
    /// @return a result holding `f(value())`, or this result's error
    template<typename F>
    [[nodiscard]] constexpr auto transform(F&& f) const noexcept
    {
        using Next = decltype(forward<F>(f)(m_stored.value));
        if (has_value())
        {
            return Result<Next, E>{
                static_cast<Next>(forward<F>(f)(m_stored.value)),
            };
        }
        return Result<Next, E>::err(m_stored.error);
    }

private:
    /// Disambiguates the error constructor from the value constructor, whose
    /// parameter is also the first argument.
    struct ErrorTag
    {
    };

    /// @param error the error value
    /// @post the stored state is `Err` and the error arm is live
    /// @note The `ErrorTag` parameter is unnamed on purpose: it exists only to
    /// select this overload, and naming it would trip `-Wunused-parameter`.
    constexpr Result(E error, [[maybe_unused]] ErrorTag tag) noexcept
        : m_stored{T{}, error, ResultState::Err}
    {
    }

    /// The arms and the tag in declaration order. One member, so `Result` has
    /// exactly this layout, and a complete type, so the size assertion below
    /// can sit at class scope.
    struct Stored
    {
        T value{};  ///< the success value; live when `state` is `Ok`
        E error{};  ///< the error value; live when `state` is `Err`
        ResultState state{ResultState::Err};  ///< invariant: names the live arm
    };

    // Class scope, so the check runs for every instantiation, including one
    // that only ever builds an error, which a check inside the value
    // constructor would miss. `detail::result_size` is the documented formula,
    // not a bound.
    static_assert(sizeof(Stored) == detail::result_size<T, E>(),
                  "a Result is its two arms plus a one-byte tag, each at its "
                  "own alignment");
    static_assert(is_trivially_copyable_v<Stored>,
                  "no destructor and no copy constructor: a Result must stay "
                  "memcpy-able");

    Stored m_stored;  ///< the arms and the tag
};
}  // namespace dreadstd::core

// clang-format off
/// Propagates an error out of the enclosing function.
///
/// `DREADSTD_TRY(call())` evaluates `call()` exactly once, and when it holds an error returns that
/// error from the enclosing function; otherwise the expression's value is the success value. The
/// three-call case `x = DREADSTD_TRY(f()); y = DREADSTD_TRY(g(x)); return DREADSTD_TRY(h(y));` is
/// the shape it exists for.
///
/// @param expression a `Result<T, E>` whose `E` is the enclosing function's error type
/// @return the success value, on the path that did not return
///
/// @note A GNU statement expression, an extension. The library pins one compiler, clang 23, so a
/// documented extension is cheaper than a macro that cannot early-return at all. The headers
/// themselves never expand it, so `check-floor`'s `-pedantic-errors` still describes them; only a
/// translation unit that USES it needs `-Wno-gnu-statement-expression-from-macro-expansion`.
///
/// @note Not constant-evaluable: clang rejects a statement expression in a constant expression,
/// so a function that uses it loses `constexpr` and cannot appear in a `static_assert`.
/// `and_then`/`transform` are the propagation forms that work at compile time; this macro is for
/// runtime paths only.
///
/// @note What is not caught: the enclosing function must return the same `Result<T, E>` type, and a
/// mismatch is diagnosed at the `return` rather than where the macro is written. Inside a lambda it
/// returns from the lambda, not from the caller of the lambda.
#define DREADSTD_TRY(expression)                                                     \
    ({                                                                               \
        auto dreadstd_try_result{(expression)};                                      \
        if (!dreadstd_try_result.has_value())                                        \
        {                                                                            \
            return decltype(dreadstd_try_result)::err(dreadstd_try_result.error());  \
        }                                                                            \
        dreadstd_try_result.value();                                                 \
    })
// clang-format on
