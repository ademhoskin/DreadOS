// Compile-fail evidence for str_view.hpp's array-constructor contract.
//
// The array constructor views `N - 1` bytes and requires the last byte to be
// `'\0'`. A non-terminated array is a contract violation, which in constant
// evaluation is a compile error -- the case this TU proves. No passing test can
// prove a constructor refuses an array; a TU that compiles says nothing about the
// call that must not.
//
// Exactly one `CASE_*` macro is defined per test run, so each refusal is proven
// on its own. Delete the check and this compiles; ctest then fails.

#include <dreadstd/core/str_view.hpp>

namespace
{
/// Three bytes of data and no terminator: the constructor must refuse it rather
/// than silently drop the final byte.
constexpr char NOT_TERMINATED[3] = {'a', 'b', 'c'};
}  // namespace

auto main() -> int
{
    using dreadstd::core::StrView;
#if defined(CASE_STRVIEW_NON_TERMINATED_ARRAY)
    constexpr StrView view{NOT_TERMINATED};
    return static_cast<int>(view.size());
#else
#error "define exactly one CASE_* macro: this file only exists to fail"
#endif
}
