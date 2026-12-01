#pragma once

/// @file str_view.hpp
/// @brief A non-owning view over bytes, and a fixed-capacity string that owns
/// them.
///
/// A `StrView` is a pointer and a length: it does not own, allocate or extend
/// lifetime, and `operator[]` is unchecked because a branch per access is what
/// the fast path avoids. `substr`, `first` and `last` do trap, for the same
/// reason `Span::first` does: a view sliced too far is a security bug, and one
/// compare per slice is affordable. It is built from a pointer and a count, or
/// from a character array — a string literal, in the common case — whose last
/// byte, the terminator, is not part of the view.
///
/// A `String<N>` is `N` bytes of storage and a length, with one byte reserved
/// for a terminator, so `capacity` is `N - 1` and nothing here allocates. It is
/// trivially copyable — no destructor — so a copied string is independent of
/// its source and a string can live in a `Result` or a fixed-size table with no
/// registration anywhere.
///
/// **Both hold bytes, not characters.** Neither type decodes UTF-8, counts code
/// points or knows what a character is. `String::c_str` is the one place a NUL
/// ends the value, and it says so.
///
/// **Storage is `char`, the value API is `u8`.** A literal is a `char[]`, so
/// the storage and the raw pointers (`data`, `c_str`) stay `char const*` and
/// stay `constexpr`; that is the literal and C-interop boundary. Everything
/// that reads a byte as a value — `operator[]`, `find`, `begin`/`end` through
/// `StrViewIterator`, `bytes()` and the byte-taking `String::push_back` —
/// speaks `u8`, so a `char` whose signedness the target chooses can never
/// sign-extend into a comparison or an arithmetic result. Comparisons compare
/// unsigned bytes because the type says so, not because a cast at each call
/// site makes it.
///
/// @unc Neither type requires a terminator, and
/// nothing here knows whether `data()` points at a byte that is still alive: a
/// view of a dead buffer is accepted, because a lifetime is not something this
/// type can see (design §5.7). A `StrView` does not carry an encoding, so
/// `find`, `starts_with` and `operator<` compare bytes and an operation that
/// reads a code point — a length in characters, a case fold — is not available
/// and must not be written against this type. The array constructor refuses an
/// array whose last byte is not `'\0'`, so a buffer that is not a literal must
/// use the two-argument form. `String<N>` checks that a write fits, not that
/// its bytes form anything: `append` stores an embedded NUL and `view()`
/// returns it, while `c_str()` ends the value there, so a string holding a NUL
/// has two different lengths depending on which accessor the caller reads.
/// `String<N>` also has no destructor, no copy-on-write and no growth:
/// exceeding the capacity is `StringError::Full`, never an allocation.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/byte_cast.hpp>
#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/result.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::core
{
/// Why a `StrView` query had no answer.
///
/// One enumerator, because a byte view has exactly one way to fail a search:
/// the byte is not there. `find` returns this rather than a sentinel index,
/// because a sentinel is a value the type system cannot see (design §5.2).
enum class StrViewError : u8
{
    NotFound,  ///< `find` reached the end without matching
};

/// The iterator `StrView::begin` and `StrView::end` return: a position in a
/// `Span<char const>` that reads as `u8`.
///
/// @note The cast is in `operator*`, one zero-extending load, so a loop over a
/// view lowers to the same code as a walk over `u8 const*`. Unlike `bytes()`,
/// this stays `constexpr`: the storage is still `char`, and reading it as an
/// unsigned byte is a conversion, not a cast.
class StrViewIterator
{
public:
    /// @param data the view being walked
    /// @param index the byte position
    constexpr explicit StrViewIterator(Span<char const> data,
                                       usize index) noexcept
        : m_data{data}, m_index{index}
    {
    }

    /// @return the byte at this position, as an unsigned value
    [[nodiscard]] constexpr auto operator*() const noexcept -> u8
    {
        return static_cast<u8>(m_data[m_index]);
    }

    /// @return this iterator, advanced by one byte
    constexpr auto operator++() noexcept -> StrViewIterator&
    {
        ++m_index;
        return *this;
    }

    /// @return a copy at the position before the increment
    constexpr auto operator++(int) noexcept -> StrViewIterator
    {
        StrViewIterator const previous{*this};
        ++m_index;
        return previous;
    }

    /// @param rhs the other iterator
    /// @return true only for the same view at the same position; iterators from
    /// different views, including a `substr`, are not required to compare equal
    /// @note `a - b` is the index difference within one view
    [[nodiscard]] constexpr auto
    operator==(StrViewIterator const& rhs) const noexcept -> bool
    {
        return m_data.data() == rhs.m_data.data() && m_index == rhs.m_index;
    }

    /// @param lhs the position further along
    /// @param rhs the position earlier along
    /// @return the byte distance between the two
    [[nodiscard]] friend constexpr auto operator-(StrViewIterator lhs,
                                                  StrViewIterator rhs) noexcept
        -> isize
    {
        return static_cast<isize>(lhs.m_index) -
               static_cast<isize>(rhs.m_index);
    }

private:
    Span<char const> m_data;  ///< the view being walked
    usize m_index{};          ///< the byte position
};

/// A non-owning view over `size()` bytes.
///
/// Construct from a pointer and a count, or from a character array — a string
/// literal is the common case, and the array's last byte, its terminator, is
/// not part of the view. There is deliberately no constructor from a bare `char
/// const*`: that would be a hidden `strlen`, and refusing it is the point.
class StrView
{
public:
    /// An empty view.
    constexpr StrView() noexcept = default;

    /// @param data the first byte; may be null only when `count` is 0
    /// @param count the number of bytes, terminator included if the caller
    /// counts one
    constexpr StrView(char const* data, usize count) noexcept
        : m_data{data, count}
    {
    }

    /// Views a terminated character array, without its terminator.
    ///
    /// @tparam N the array length the compiler sees, terminator included for a
    /// literal
    /// @param text the array to view; `N - 1` bytes are viewed
    /// @note This is the spelling that makes `StrView{"text"}` a view of the
    /// four bytes `text`.
    /// @pre `text[N - 1] == '\0'`
    /// @note Traps through `contract_violation()` when the last byte is not a
    /// terminator: a buffer of data is spelled `StrView{data, size}`.
    template<usize N>
    constexpr StrView(char const (&text)[N]) noexcept : m_data{text, N - 1}
    {
        if (text[N - 1] != '\0')
        {
            contract_violation();
        }
    }

    /// @param bytes the bytes to view
    constexpr explicit StrView(Span<char const> bytes) noexcept : m_data{bytes}
    {
    }

    /// @return the first byte, or null for a default-constructed view
    [[nodiscard]] constexpr auto data() const noexcept -> char const*
    {
        return m_data.data();
    }

    /// @return the number of bytes
    [[nodiscard]] constexpr auto size() const noexcept -> usize
    {
        return m_data.size();
    }

    /// @return whether the view has no bytes
    [[nodiscard]] constexpr auto empty() const noexcept -> bool
    {
        return m_data.empty();
    }

    /// @return an iterator over the first byte, reading each as `u8`
    /// @note For range-for. Neither `begin` nor `end` checks a bound: the
    /// iterator is the bound. It stays `constexpr`, so `for (u8 byte : view)`
    /// works in a constant expression.
    [[nodiscard]] constexpr auto begin() const noexcept -> StrViewIterator
    {
        return StrViewIterator(m_data, 0);
    }

    /// @return an iterator one past the last byte
    [[nodiscard]] constexpr auto end() const noexcept -> StrViewIterator
    {
        return StrViewIterator(m_data, m_data.size());
    }

    /// @return the same storage, read as unsigned bytes
    /// @note Not `constexpr`, unlike the accessors around it: the byte view is
    /// formed by `core/byte_cast.hpp`, the library's one cast site, and its
    /// casts are not allowed in a constant expression. The view aliases the
    /// literal or buffer `data()` points at, so it is valid exactly as long as
    /// that storage is.
    [[nodiscard]] auto bytes() const noexcept -> Span<u8 const>
    {
        return as_const_byte_span(m_data);
    }

    /// @param index the byte index
    /// @return the byte as an unsigned value, copied out; the view is
    /// read-only, so there is nothing to write through it
    /// @pre `index < size()`
    /// @warning Unchecked: no branch. Use `first`/`last`/`substr` when the
    /// bound is not already proven.
    [[nodiscard]] constexpr auto operator[](usize index) const noexcept -> u8
    {
        return static_cast<u8>(m_data[index]);
    }

    /// @param pos the first byte to include
    /// @param count how many bytes
    /// @return a view of `count` bytes starting at `pos`
    /// @pre `pos + count <= size()`
    /// @note Traps through `contract_violation()`, like `Span::subspan`.
    [[nodiscard]] constexpr auto substr(usize pos, usize count) const noexcept
        -> StrView
    {
        if (pos > m_data.size() || count > m_data.size() - pos)
        {
            contract_violation();
        }
        return StrView(m_data.subspan(pos, count));
    }

    /// @param count how many bytes from the front
    /// @return a view of the first `count` bytes
    /// @pre `count <= size()`
    [[nodiscard]] constexpr auto first(usize count) const noexcept -> StrView
    {
        if (count > m_data.size())
        {
            contract_violation();
        }
        return StrView(m_data.first(count));
    }

    /// @param count how many bytes from the back
    /// @return a view of the last `count` bytes
    /// @pre `count <= size()`
    [[nodiscard]] constexpr auto last(usize count) const noexcept -> StrView
    {
        if (count > m_data.size())
        {
            contract_violation();
        }
        return StrView(m_data.subspan(m_data.size() - count, count));
    }

    /// @param prefix the bytes to compare against
    /// @return whether this view begins with every byte of `prefix`
    /// @note An empty prefix is a prefix of every view, including an empty one.
    [[nodiscard]] constexpr auto starts_with(StrView prefix) const noexcept
        -> bool
    {
        if (prefix.size() > m_data.size())
        {
            return false;
        }
        for (usize i{0}; i < prefix.size(); ++i)
        {
            if (static_cast<u8>(m_data[i]) != prefix[i])
            {
                return false;
            }
        }
        return true;
    }

    /// @param needle the byte to look for, as an unsigned value
    /// @return the index of the first occurrence, or `StrViewError::NotFound`
    /// @note Linear, and no sentinel: the "not there" answer is an error arm a
    /// caller cannot read as an index.
    [[nodiscard]] constexpr auto find(u8 needle) const noexcept
        -> Result<usize, StrViewError>
    {
        for (usize i{0}; i < m_data.size(); ++i)
        {
            if (static_cast<u8>(m_data[i]) == needle)
            {
                return Result<usize, StrViewError>::ok(i);
            }
        }
        return Result<usize, StrViewError>::err(StrViewError::NotFound);
    }

private:
    Span<char const>
        m_data;  ///< the bytes; empty only for a default-constructed view
};

/// @param lhs the left view
/// @param rhs the right view
/// @return whether both views hold the same bytes
/// @note Compares content, not identity: two views of two buffers are equal
/// when their bytes are.
[[nodiscard]] constexpr auto operator==(StrView lhs, StrView rhs) noexcept
    -> bool
{
    if (lhs.size() != rhs.size())
    {
        return false;
    }
    for (usize i{0}; i < lhs.size(); ++i)
    {
        if (lhs[i] != rhs[i])
        {
            return false;
        }
    }
    return true;
}

/// @param lhs the left view
/// @param rhs the right view
/// @return whether `lhs` sorts before `rhs` in byte order
/// @note Bytes are compared as `unsigned char` values, so the order is the same
/// on a target whose `char` is signed and one whose `char` is unsigned; a
/// shorter view that is a prefix of a longer one sorts first.
[[nodiscard]] constexpr auto operator<(StrView lhs, StrView rhs) noexcept
    -> bool
{
    usize const common{lhs.size() < rhs.size() ? lhs.size() : rhs.size()};
    for (usize i{0}; i < common; ++i)
    {
        u8 const left{lhs[i]};
        u8 const right{rhs[i]};
        if (left != right)
        {
            return left < right;
        }
    }
    return lhs.size() < rhs.size();
}

/// @param lhs the left view
/// @param rhs the right view
/// @return whether `lhs` sorts before or equal to `rhs`
[[nodiscard]] constexpr auto operator<=(StrView lhs, StrView rhs) noexcept
    -> bool
{
    return !(rhs < lhs);
}

/// @param lhs the left view
/// @param rhs the right view
/// @return whether `lhs` sorts after `rhs`
[[nodiscard]] constexpr auto operator>(StrView lhs, StrView rhs) noexcept
    -> bool
{
    return rhs < lhs;
}

/// @param lhs the left view
/// @param rhs the right view
/// @return whether `lhs` sorts after or equal to `rhs`
[[nodiscard]] constexpr auto operator>=(StrView lhs, StrView rhs) noexcept
    -> bool
{
    return !(lhs < rhs);
}

/// Why a `String` refused a write.
enum class StringError : u8
{
    Full,  ///< `capacity` bytes are already stored
};

/// A string of at most `N - 1` bytes, held in `N` bytes of storage.
///
/// @tparam N the size of the storage in bytes, terminator included; at least 1
///
/// @invariant `m_data[m_size]` is `'\0'` and every byte inside the capacity is
/// initialized, so `c_str()` never reads indeterminate storage, including on a
/// string that was never written to.
///
/// @note Trivially copyable on purpose: the storage is the whole object, so a
/// copy is a byte copy and there is no destructor, no allocation and no
/// lifetime to manage.
template<usize N>
    requires (N >= 1)
class String
{
public:
    /// The number of bytes this string can hold, excluding the terminator.
    static constexpr usize k_capacity{N - 1};

    /// An empty string: the storage is zeroed, so `c_str()` is terminated
    /// before any write.
    constexpr String() noexcept = default;

    /// Appends one byte.
    ///
    /// @param value the byte to append, which may be `'\0'`
    /// @return success, or `StringError::Full` when `k_capacity` bytes are
    /// already stored
    /// @post on failure nothing was written and the string is unchanged
    [[nodiscard]] constexpr auto push_back(u8 value) noexcept
        -> Result<Unit, StringError>
    {
        if (m_size == k_capacity)
        {
            return Result<Unit, StringError>::err(StringError::Full);
        }
        bytes()[m_size] = static_cast<char>(value);
        ++m_size;
        bytes()[m_size] = '\0';
        return Result<Unit, StringError>::ok(Unit{});
    }

    /// Appends every byte of `text`.
    ///
    /// @param text the bytes to append; an embedded NUL is stored like any
    /// other byte
    /// @return success, or `StringError::Full` when the bytes do not fit
    /// @post on failure nothing was written: this is all-or-nothing, never a
    /// truncated prefix
    [[nodiscard]] constexpr auto append(StrView text) noexcept
        -> Result<Unit, StringError>
    {
        if (text.size() > k_capacity - m_size)
        {
            return Result<Unit, StringError>::err(StringError::Full);
        }
        for (usize i{0}; i < text.size(); ++i)
        {
            bytes()[m_size + i] = static_cast<char>(text[i]);
        }
        m_size          += text.size();
        bytes()[m_size]  = '\0';
        return Result<Unit, StringError>::ok(Unit{});
    }

    /// @return a view of the stored bytes, excluding the terminator
    [[nodiscard]] constexpr auto view() const noexcept -> StrView
    {
        return StrView{m_data.data(), m_size};
    }

    /// @return the bytes, terminated by the `'\0'` this type maintains
    /// @note For a platform call that wants a C string. The value ends at the
    /// first `'\0'`, which for a string holding an embedded NUL is earlier than
    /// `view().size()`.
    [[nodiscard]] constexpr auto c_str() const noexcept -> char const*
    {
        return m_data.data();
    }

private:
    /// @return a view over the storage, so indexing happens in `Span`
    [[nodiscard]] constexpr auto bytes() noexcept -> Span<char>
    {
        return Span<char>{m_data.data(), N};
    }

    /// @return a view over the storage, so indexing happens in `Span`
    [[nodiscard]] constexpr auto bytes() const noexcept -> Span<char const>
    {
        return Span<char const>{m_data.data(), N};
    }

    Array<char, N>
        m_data{};    ///< the bytes, then the terminator inside the spare byte
    usize m_size{};  ///< the number of stored bytes; always `<= k_capacity`
};
}  // namespace dreadstd::core
