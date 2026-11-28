#pragma once

/// @file bitmap.hpp
/// @brief A fixed-extent set of `N` bits, stored in 64-bit words.
///
/// `Bitmap<N>` is the indexed set: `test`, `set` and `clear` take a bit number,
/// `find_first` returns the lowest set bit, and `count` returns how many are set.
/// It owns its storage inline, allocates nothing, and is trivially copyable, so a
/// bitmap can be copied as bytes or used in a constant expression.
///
/// **Bounds are a precondition.** `test`, `set` and `clear` trap through
/// `DREADSTD_DEBUG_ASSERT` when the index is `>= N`, which is a debug-build check
/// only; in a release build an out-of-range index is undefined behaviour. The
/// bit number is not a length and there is no `at()`: a caller that cannot prove
/// the bound has the wrong type.
///
/// **The word count is `ceil(N / 64)`.** Bits at or above `N` in the last word
/// stay zero: every mutator is masked by construction, default construction
/// zeroes the words, and the storage is private, so no valid object can carry
/// one. The invariant is what lets `find_first` scan whole words without masking
/// the tail. `sizeof` is `8 * ceil(N / 64)`, and `alignof` is `alignof(u64)`.
///
/// @unc The index precondition in a release build: `set(N)` writes into the next
/// word if one exists and past the array if it does not, and neither the write
/// nor a later `find_first` reports it. `find_first` returns
/// `Result<usize, BitmapError>`, which costs two words where a sentinel index
/// would cost one; the bytes are spent so that "not found" cannot be confused
/// with a bit number. Clearing a bit that is already clear, and setting one
/// that is already set, are not errors and are not reported. A `Bitmap` is also
/// not synchronized: sharing one between cores is the caller's problem.

#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
/// Why a `Bitmap` query found no bit.
enum class BitmapError : u8
{
    NotFound  ///< every bit in the range is clear
};

/// A set of `N` bits, in 64-bit words.
///
/// @tparam N the number of bits; required to be nonzero
///
/// @invariant Bits at or above `N` in the final word are zero.
/// @note The words are private and the type has no constructor taking them, so
/// the invariant is reachable only through `set` and `clear`, which honour it.
template<usize N> class Bitmap
{
public:
    static_assert(N > 0, "a bitmap holds at least one bit; an empty set is not a bitmap");

    /// An all-zero bitmap.
    ///
    /// @post `none()` and `count() == 0`
    constexpr Bitmap() noexcept = default;

    /// @param index the bit number
    /// @return whether the bit is set
    /// @pre `index < N`
    /// @note Traps through `DREADSTD_DEBUG_ASSERT` in a debug build; unchecked in a
    /// release build.
    [[nodiscard]] constexpr auto test(usize index) const noexcept -> bool
    {
        DREADSTD_DEBUG_ASSERT(index < N);
        return (words()[word_of(index)] & bit_of(index)) != u64{};
    }

    /// Sets a bit, leaving every other bit unchanged.
    ///
    /// @param index the bit number
    /// @pre `index < N`
    /// @post `test(index)`
    /// @note Setting a bit that is already set is not an error.
    constexpr auto set(usize index) noexcept -> void
    {
        DREADSTD_DEBUG_ASSERT(index < N);
        words()[word_of(index)] |= bit_of(index);
    }

    /// Clears a bit, leaving every other bit unchanged.
    ///
    /// @param index the bit number
    /// @pre `index < N`
    /// @post `!test(index)`
    /// @note Clearing a bit that is already clear is not an error.
    constexpr auto clear(usize index) noexcept -> void
    {
        DREADSTD_DEBUG_ASSERT(index < N);
        words()[word_of(index)] &= ~bit_of(index);
    }

    /// Finds the lowest set bit.
    ///
    /// @return the index of the lowest set bit, or `BitmapError::NotFound` when
    /// every bit is clear
    /// @note Scans one word at a time and stops at the first nonzero word, so a
    /// set near the front costs one load.
    [[nodiscard]] constexpr auto find_first() const noexcept -> Result<usize, BitmapError>
    {
        for (usize word = 0; word < k_word_count; ++word)
        {
            u64 const bits = words()[word];
            if (bits != u64{})
            {
                usize const offset =
                    static_cast<usize>(__builtin_ctzll(static_cast<unsigned long long>(bits)));
                return Result<usize, BitmapError>::ok(word * k_word_bits + offset);
            }
        }
        return Result<usize, BitmapError>::err(BitmapError::NotFound);
    }

    /// @return the number of set bits
    /// @note Sums one popcount per word. The result cannot overflow `usize`: it
    /// is at most `N`, and `N` is a `usize`.
    [[nodiscard]] constexpr auto count() const noexcept -> usize
    {
        usize total = 0;
        for (u64 const word : m_words)
        {
            total +=
                static_cast<usize>(__builtin_popcountll(static_cast<unsigned long long>(word)));
        }
        return total;
    }

    /// @return whether at least one bit is set
    [[nodiscard]] constexpr auto any() const noexcept -> bool
    {
        for (u64 const word : m_words)
        {
            if (word != u64{})
            {
                return true;
            }
        }
        return false;
    }

    /// @return whether no bit is set
    [[nodiscard]] constexpr auto none() const noexcept -> bool
    {
        return !any();
    }

    /// Clears every bit.
    ///
    /// @post `none()` and `count() == 0`
    constexpr auto clear_all() noexcept -> void
    {
        for (u64& word : m_words)
        {
            word = u64{};
        }
    }

private:
    /// The number of bits in one storage word.
    static constexpr usize k_word_bits = 64;

    /// The number of words needed to hold `N` bits.
    static constexpr usize k_word_count = (N + k_word_bits - 1) / k_word_bits;

    /// @param index the bit number
    /// @return the index of the word holding it
    [[nodiscard]] static constexpr auto word_of(usize index) noexcept -> usize
    {
        return index / k_word_bits;
    }

    /// @param index the bit number
    /// @return the word with only that bit set
    [[nodiscard]] static constexpr auto bit_of(usize index) noexcept -> u64
    {
        return u64{1} << (index % k_word_bits);
    }

    /// @return a view over the storage, so indexing happens in `Span`
    [[nodiscard]] constexpr auto words() noexcept -> Span<u64>
    {
        return Span<u64>(m_words, k_word_count);
    }

    /// @return a view over the storage, so indexing happens in `Span`
    [[nodiscard]] constexpr auto words() const noexcept -> Span<u64 const>
    {
        return Span<u64 const>(m_words, k_word_count);
    }

    u64 m_words[k_word_count]{};  ///< the bits; zero above `N` in the last word
};
}  // namespace dreadstd::core
