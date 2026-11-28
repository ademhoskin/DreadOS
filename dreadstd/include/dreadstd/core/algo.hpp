#pragma once

/// @file algo.hpp
/// @brief Ordering and search over `Span`: `sort`, `lower_bound`, `find`.
///
/// Three operations on a view the caller already owns: `sort` reorders it, `lower_bound` answers
/// where a value belongs in an ordered range, and `find` answers where a value is in any range.
/// None of them allocates: a range is a pointer and a length, and the work happens in place.
///
/// **`sort` is an introsort.** It partitions around a median-of-three pivot, finishes a short range
/// with insertion sort, and keeps a depth budget of twice `log2(n)`: when the budget is spent --
/// the case a quicksort degenerates to quadratic on -- the remaining range is heapsorted, so the
/// worst case is O(n log n) comparisons and swaps. The budget is what makes the quadratic case
/// unreachable rather than unlikely. Recursion is into the smaller partition only and the larger
/// one is a loop, so the stack depth is O(log n) even before the budget bounds it, and no frame is
/// more than a few words.
///
/// **`lower_bound` is O(log n) comparisons** over a range already ordered by `<`. It returns the
/// first position whose element is not less than the value, so an absent value yields its insertion
/// point rather than a "not found": the answer is an index either way.
///
/// **`find` is O(n) comparisons** over an unordered range and returns `Result<usize, SearchError>`
/// rather than an index with a sentinel, because no index can mean "absent" without a caller
/// remembering which one it is.
///
/// - `constexpr` throughout, so a sorted table and a lookup into it can be a `static_assert`.
///
/// - No allocation, no lock, no standard header: `Span` is the range, and the only helper is
/// `swap` from `detail/utility.hpp`.
///
/// @unc Ordering is `operator<` on the element type and nothing else: `sort` does not check that
/// `<` is a strict weak ordering, and a comparator that is not one makes the result arbitrary
/// rather than wrong in a detectable way. `sort` reorders in place, so it invalidates any stored
/// pointer or index into the range, and it needs an element type that is move-assignable --
/// `Span<T const>` is refused by the concept, not trapped. Nothing here is synchronized: a
/// concurrent reader of a range being sorted sees a half-partitioned array, and no primitive in
/// this header states a threading model, so an externally synchronized caller is the only correct
/// one. `lower_bound` on a range that is not ordered returns a meaningless index and does not
/// report it. `find` compares with `==` only, so it finds the first element equal to the value and
/// no near match, and it reads every element up to the match -- a range of elements whose `==` has
/// side effects is outside what this header promises.

#include <dreadstd/core/detail/utility.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
using dreadstd::core::detail::move;
using dreadstd::core::detail::swap;
/// An element type ordered by `operator<`.
///
/// @tparam T the candidate type
template<typename T>
concept Ordered = requires(T const& lhs, T const& rhs) { static_cast<bool>(lhs < rhs); };

/// An element type a search can compare for equality.
///
/// @tparam T the candidate type
template<typename T>
concept Equatable = requires(T const& lhs, T const& rhs) { static_cast<bool>(lhs == rhs); };

/// An element type `sort` can reorder in place.
///
/// The move-assignment requirement is what refuses a `Span<T const>`: sorting through a const view
/// would write through storage the caller promised not to write, so it is a constraint failure at
/// the call rather than an error inside the partition.
///
/// @tparam T the candidate type
template<typename T>
concept Sortable = Ordered<T> && requires(T& a, T& b) { a = move(b); };

/// Why a linear search found nothing.
enum class SearchError : u8
{
    NotFound  ///< no element compares equal to the value
};

namespace detail
{
/// Ranges at or below this length are finished by insertion sort.
///
/// Below this many elements the partition's bookkeeping costs more than the shifts it replaces,
/// and the depth the recursion never reaches is the depth this saves.
inline constexpr usize INSERTION_SORT_THRESHOLD = 16;

/// Sorts `range` by shifting each element left past the larger ones.
///
/// @tparam T the element type
/// @param range the elements to sort
/// @note O(n^2) comparisons in the worst case and the right loop for a short range: already
/// ordered input costs one comparison per element.
template<typename T> constexpr auto insertion_sort(Span<T> range) noexcept -> void
{
    for (usize current = 1; current < range.size(); ++current)
    {
        for (usize hole = current; hole > 0 && range[hole] < range[hole - 1]; --hole)
        {
            swap(range[hole], range[hole - 1]);
        }
    }
}

/// Restores the max-heap property at `root` over `count` elements.
///
/// @tparam T the element type
/// @param range the heap
/// @param root the index to sift down, below `count`
/// @param count the number of elements in the heap
template<typename T>
constexpr auto sift_down(Span<T> range, usize root, usize count) noexcept -> void
{
    usize current = root;
    while (true)
    {
        usize child = current * 2 + 1;
        if (child >= count)
        {
            return;
        }
        if (child + 1 < count && range[child] < range[child + 1])
        {
            ++child;
        }
        if (!(range[current] < range[child]))
        {
            return;
        }
        swap(range[current], range[child]);
        current = child;
    }
}

/// Sorts `range` in place by building a max-heap and draining it.
///
/// @tparam T the element type
/// @param range the elements to sort
/// @note O(n log n) comparisons and O(1) extra space, in every case. This is the introsort
/// fallback: it is slower than a partition when the pivot is good and never quadratic when it is
/// not, which is the property the depth budget buys.
template<typename T> constexpr auto heap_sort(Span<T> range) noexcept -> void
{
    usize const count = range.size();
    for (usize root = count / 2; root > 0; --root)
    {
        sift_down(range, root - 1, count);
    }
    for (usize remaining = count; remaining > 1; --remaining)
    {
        swap(range[0], range[remaining - 1]);
        sift_down(range, 0, remaining - 1);
    }
}

/// Partitions `range` around a median-of-three pivot.
///
/// @tparam T the element type
/// @param range the elements to partition; at least three are required
/// @return the pivot's final position; every element before it is less than every element after it
/// @note The pivot is the median of the first, middle and last elements, which is what keeps an
/// already ordered or reverse ordered range split near the middle instead of at an end. An
/// all-equal range has no such median -- every candidate compares equal -- and splits one element
/// off per level, which is the case the depth budget exists for.
template<typename T> constexpr auto partition(Span<T> range) noexcept -> usize
{
    usize const last   = range.size();
    usize const middle = last / 2;
    if (range[middle] < range[0])
    {
        swap(range[middle], range[0]);
    }
    if (range[last - 1] < range[0])
    {
        swap(range[last - 1], range[0]);
    }
    if (range[last - 1] < range[middle])
    {
        swap(range[last - 1], range[middle]);
    }
    swap(range[middle], range[0]);

    usize split = 0;
    for (usize current = 1; current < last; ++current)
    {
        if (range[current] < range[0])
        {
            ++split;
            swap(range[split], range[current]);
        }
    }
    swap(range[0], range[split]);
    return split;
}

/// Twice the base-two logarithm of `count`, without a division.
///
/// @param count the number of elements
/// @return the depth budget for a partition of `count` elements
/// @note Twice, because a median-of-three pivot leaves a small constant of unbalanced splits
/// (a 3:1 split costs two levels for one bit) and one per level would trip the fallback on input a
/// quicksort handles in O(n log n).
[[nodiscard]] constexpr auto sort_depth(usize count) noexcept -> usize
{
    usize depth = 0;
    for (usize remaining = count; remaining > 1; remaining /= 2)
    {
        ++depth;
    }
    return depth * 2;
}

/// The introsort: insertion sort for short ranges, partitions while the budget lasts, heapsort
/// when it runs out.
///
/// @tparam T the element type
/// @param range the elements to sort
/// @param depth the remaining partition budget
/// @note Recurses into the smaller partition and loops over the larger, so the stack depth is
/// O(log n) and the budget is O(2 log2 n) partitions on any path.
template<typename T> constexpr auto intro_sort(Span<T> range, usize depth) noexcept -> void
{
    while (true)
    {
        usize const count = range.size();
        if (count <= INSERTION_SORT_THRESHOLD)
        {
            insertion_sort(range);
            return;
        }
        if (depth == 0)
        {
            heap_sort(range);
            return;
        }
        --depth;

        usize const split = partition(range);
        usize const left  = split;
        usize const right = count - left - 1;
        if (left < right)
        {
            intro_sort(range.first(split), depth);
            range = range.subspan(split + 1, count - split - 1);
        }
        else
        {
            intro_sort(range.subspan(split + 1, count - split - 1), depth);
            range = range.first(split);
        }
    }
}
}  // namespace detail

/// Sorts a range in place, ascending, by `operator<`.
///
/// @tparam T the element type; move-assignable and ordered by `<`
/// @param view the range to sort, empty or one element costs nothing
/// @note O(n log n) comparisons and swaps in the worst case, O(1) extra space, O(log n) stack. An
/// already ordered, reverse ordered or all-equal range is a case of that bound, not an exception to
/// it: the last two are what the median-of-three pivot and the heapsort fallback are for.
/// @note Not a stable sort: equal elements come out in any order, because nothing here carries the
/// position they arrived in.
template<Sortable T> constexpr auto sort(Span<T> view) noexcept -> void
{
    if (view.size() < 2)
    {
        return;
    }
    detail::intro_sort(view, detail::sort_depth(view.size()));
}

/// Finds the first position in an ordered range whose element is not less than `value`.
///
/// @tparam T the element type; ordered by `<`
/// @param view the range, ordered ascending by `<`
/// @param value the value whose position is asked for
/// @return the index of the first element for which `!(element < value)`, so `view.size()` when
/// every element is less than `value`
/// @note O(log n) comparisons. The answer is a position, not a hit: an absent value reports where
/// it would have been inserted, which is why there is no error arm.
/// @pre `view` is ordered by `<`; an unordered range yields a meaningless index, not a trap.
template<Ordered T>
[[nodiscard]] constexpr auto lower_bound(Span<T const> view, T const& value) noexcept -> usize
{
    usize first = 0;
    usize count = view.size();
    while (count != 0)
    {
        usize const step   = count / 2;
        usize const middle = first + step;
        if (view[middle] < value)
        {
            first  = middle + 1;
            count -= step + 1;
        }
        else
        {
            count = step;
        }
    }
    return first;
}

/// Finds the first element of a range that equals `value`.
///
/// @tparam T the element type; comparable with `==`
/// @param view the range, in any order
/// @param value the value to look for
/// @return the index of the first matching element, or `SearchError::NotFound`
/// @note O(n) comparisons in the worst case, and it stops at the match. `Result<usize,
/// SearchError>` is two words where a sentinel index would be one; the second word is spent so that
/// "absent" cannot be mistaken for an index.
template<Equatable T>
[[nodiscard]] constexpr auto find(Span<T const> view, T const& value) noexcept
    -> Result<usize, SearchError>
{
    for (usize index = 0; index < view.size(); ++index)
    {
        if (view[index] == value)
        {
            return Result<usize, SearchError>::ok(index);
        }
    }
    return Result<usize, SearchError>::err(SearchError::NotFound);
}
}  // namespace dreadstd::core
