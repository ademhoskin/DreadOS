#pragma once

/// @file widths.hpp
/// @brief The fixed-width integer aliases, without `<cstdint>`.
///
/// The public home of `u8`..`u64`, `i8`..`i64`, `usize` and `isize`. `result.hpp` and
/// `nums.hpp` build on these aliases, so they are defined on their own rather than inside
/// either; a consumer may include this header directly.
///
/// @unc These are the compiler's own width macros, so they say nothing about the values held in
/// them: an alias cannot make a narrowing conversion safe, and `usize` is pointer-sized rather
/// than a fixed width, so a serialised `usize` is not portable between targets.

namespace dreadstd::core
{
// Widths come from the compiler's own type macros, not from `<cstdint>`: the
// same types, no header, and they survive `-nostdinc++`.
using u8  = __UINT8_TYPE__;   ///< 8-bit unsigned
using u16 = __UINT16_TYPE__;  ///< 16-bit unsigned
using u32 = __UINT32_TYPE__;  ///< 32-bit unsigned
using u64 = __UINT64_TYPE__;  ///< 64-bit unsigned

using i8  = __INT8_TYPE__;   ///< 8-bit signed
using i16 = __INT16_TYPE__;  ///< 16-bit signed
using i32 = __INT32_TYPE__;  ///< 32-bit signed
using i64 = __INT64_TYPE__;  ///< 64-bit signed

// `usize` is the same type as `std::size_t`, and `isize` the same as
// `std::ptrdiff_t`. The builtins are used only because they cost no header and
// are available before any include is.
using usize = __SIZE_TYPE__;     ///< object size and pointer difference; unsigned
using isize = __PTRDIFF_TYPE__;  ///< signed counterpart of usize
}  // namespace dreadstd::core
