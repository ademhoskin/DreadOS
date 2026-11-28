// Compile-fail evidence for byte_cast.hpp's span guards.
//
// `as_byte_span` refuses a writable Span with a deleted overload, and
// `as_const_byte_span(Span<T>)` refuses a nontrivial or volatile element with a
// `static_assert`; no passing test can prove a call that must not compile. So
// this file is compiled *expecting failure* -- the `compile_fail.byte_cast_*`
// tests registered in CMakeLists.txt build it once per guard and treat the
// compiler's refusal as the pass. Delete a guard and this file compiles; ctest
// then fails.
//
// Exactly one `CASE_*` macro is defined per test run, so each guard is proven on
// its own rather than the first one masking the rest.

#include <dreadstd/core/byte_cast.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

auto main() -> int
{
    using dreadstd::core::as_byte_span;
    using dreadstd::core::as_const_byte_span;
    using dreadstd::core::Span;
    using dreadstd::core::u8;
#if defined(CASE_AS_BYTE_SPAN_ON_SPAN)
    u8 buf[4]{};
    Span<u8> view{buf};
    (void)as_byte_span(view);
    return 0;
#elif defined(CASE_AS_CONST_BYTE_SPAN_NONTRIVIAL)
    struct NonTrivial
    {
        ~NonTrivial()
        {
        }
    };
    NonTrivial buf[1];
    Span<NonTrivial> view{buf};
    (void)as_const_byte_span(view);
    return 0;
#elif defined(CASE_AS_CONST_BYTE_SPAN_VOLATILE)
    u8 volatile buf[4]{};
    Span<u8 volatile> view{buf};
    (void)as_const_byte_span(view);
    return 0;
#else
#error "define exactly one CASE_* macro: this file only exists to fail"
#endif
}
