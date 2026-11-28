#pragma once

/// @file unit.hpp
/// @brief The empty success type: `Result<Unit, E>` is a value-less result.
///
/// This is the `()` of the library. "Succeeded, nothing to report" is an ordinary `Result`
/// instantiation, not a `Result<void, E>` specialization that would fork the interface — no
/// `operator*`, `value()` returning `void`, `value_or` gone — and force a case into every helper.
/// That is the `std::vector<bool>` mistake. It costs one byte in a `Result`.
///
/// @unc `Unit` carries no information, so a
/// `Result<Unit, E>` cannot say *why* it succeeded; a caller that needs a reason
/// has to return a value instead. And every `Unit` compares equal, so a mistake
/// that swaps two successful results is invisible to any comparison here.

namespace dreadstd::core
{
/// A success value carrying no information. Analogous to void in context of the library.
struct Unit
{
    /// Every `Unit` equals every other; present so generic code can compare
    /// results without special-casing the empty success type.
    [[nodiscard]] constexpr auto operator==(Unit const&) const noexcept -> bool = default;
};
}  // namespace dreadstd::core
