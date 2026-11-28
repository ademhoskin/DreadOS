// Compile-fail evidence for align.hpp's template-argument guards.
//
// Each align function rejects a bad `A` with a `static_assert`, and no passing
// test can prove that: a translation unit that compiles says nothing about a
// call that must not. So this file is compiled *expecting failure* -- the
// `compile_fail.align_*` tests registered in CMakeLists.txt build it once per
// guard and treat the compiler's refusal as the pass. Delete a guard and this
// file compiles; ctest then fails.
//
// Exactly one `CASE_*` macro is defined per test run, so each guard is proven on
// its own rather than the first one masking the rest.

#include <dreadstd/core/align.hpp>
#include <dreadstd/core/widths.hpp>

auto main() -> int
{
    using dreadstd::core::align_down;
    using dreadstd::core::align_up;
    using dreadstd::core::checked_align_up;
    using dreadstd::core::u32;
    using dreadstd::core::u8;
#if defined(CASE_ALIGN_UP_NOT_POW2)
    return static_cast<int>(align_up<3>(u32{16}));
#elif defined(CASE_ALIGN_DOWN_NOT_POW2)
    return static_cast<int>(align_down<3>(u32{16}));
#elif defined(CASE_CHECKED_ALIGN_UP_NOT_POW2)
    return static_cast<int>(checked_align_up<3>(u32{16}).has_value());
#elif defined(CASE_ALIGN_UP_MASK_TRUNCATES)
    // A - 1 is 511, which does not fit u8: the mask would be truncated.
    return static_cast<int>(align_up<512>(u8{16}));
#elif defined(CASE_ALIGN_DOWN_MASK_TRUNCATES)
    return static_cast<int>(align_down<512>(u8{16}));
#elif defined(CASE_CHECKED_ALIGN_UP_MASK_TRUNCATES)
    return static_cast<int>(checked_align_up<512>(u8{16}).has_value());
#else
#error "define exactly one CASE_* macro: this file only exists to fail"
#endif
}
