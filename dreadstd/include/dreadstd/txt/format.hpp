#pragma once

/// @file format.hpp
/// @brief `{}` substitution into a caller-supplied byte sink, and the kernel's
/// `printk`.
///
/// `format_to(sink, "{}+{}", 1, 2)` walks the format string once and hands the
/// sink the literal runs and the rendered values in order. The sink is a
/// concept with one member — `write(StrView)` — so the serial port, a ring
/// buffer, a panic buffer and a test recorder are the same code path here, and
/// **the real sink is the platform's**: dreadstd ships `NullSink` for tests and
/// nothing that touches a device.
///
/// **The subset is deliberately `{}`.** No width, no precision, no positional
/// arguments, no conversion specifiers: a placeholder is two bytes, so the
/// format string needs no parser, no state machine and no allocation, and every
/// value renders in its one obvious form. Integers render decimal, `bool` as
/// `true`/`false`, a byte as itself, a `StrView` — and a string literal, which
/// converts to one — as its bytes, and a pointer as lowercase hex behind `0x`.
///
/// **One signature, one kind of check.** A value is renderable when
/// `detail::append` has an overload for it, and each overload fills a fixed
/// 24-byte scratch buffer: twenty decimal digits and a sign, or `0x` and
/// sixteen hex digits. That is the whole allocation story — there is none. A
/// format string is checked when it is walked, so a stray brace or a
/// placeholder count that does not match the argument count traps through
/// `contract_violation()`.
///
/// @unc A wrong format string is a **run-time trap,
/// not a compile error**: the format string is data, and this header does not
/// read it in a constraint or in a constant expression, so `format_to(sink, "{}
/// {", 1)` compiles and dies when it is called. A kernel printing a message
/// must get it right; the trap is the backstop, not a diagnosis. A sink is
/// assumed honest: `write` is called with views into the caller's buffers, and
/// a sink that keeps one past the call has kept a dangling pointer. Nothing
/// here formats a floating-point value, because the library assumes no FPU
/// (`-mgeneral-regs-only`), and nothing here accepts a `char const*`: a
/// NUL-terminated string states no length, so the pointer is refused rather
/// than scanned, while a string literal converts to `StrView` and is measured
/// by its array bound. A `String<N>` is not accepted either: pass
/// `string.view()`, so the conversion is written where it happens.

#include <dreadstd/core/array.hpp>
#include <dreadstd/core/byte_cast.hpp>
#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/span.hpp>
#include <dreadstd/core/str_view.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>

namespace dreadstd::txt
{
using dreadstd::core::Array;
using dreadstd::core::Integer;
using dreadstd::core::Span;
using dreadstd::core::StrView;
using dreadstd::core::Unit;
using dreadstd::core::bit_cast;
using dreadstd::core::contract_violation;
using dreadstd::core::detail::is_same_v;
using dreadstd::core::detail::is_unsigned_v;
using dreadstd::core::u64;
using dreadstd::core::u8;
using dreadstd::core::usize;
/// A destination for formatted bytes.
///
/// One member, taking the bytes to append. It may be called any number of times
/// per `format_to`, including with adjacent views that a sink is free to
/// coalesce or not.
///
/// @tparam S the candidate type
template<typename S>
concept Sink = requires(S& sink, StrView text) {
    requires is_same_v<decltype(sink.write(text)), Unit>;
};

/// A sink that discards its input.
///
/// For a test that checks what `format_to` accepts and not what it emits, and
/// for a kernel build with the console compiled out. There is no serial sink in
/// dreadstd: that is the platform's.
struct NullSink
{
    /// Discards the bytes it is given.
    static constexpr auto write([[maybe_unused]] StrView text) noexcept -> Unit
    {
        return Unit{};
    }
};

namespace detail
{
/// The scratch buffer one value is rendered into.
///
/// 24 bytes: twenty decimal digits for the widest `u64` and one more for a
/// sign, or `0x` and sixteen hex digits, with room to spare. One buffer per
/// value, on the stack, and no path in this header allocates.
inline constexpr usize ARGUMENT_BUFFER_SIZE{24};

/// A pointer with no other reading, so a hex address is the only thing it can
/// mean.
///
/// `char*` and `char const*` are excluded: the address of a C string is almost
/// never what the caller meant, and a format argument that silently prints one
/// is a bug the compiler can refuse. Cast to `void*` where the address really
/// is the subject.
///
/// @tparam T the candidate type
template<typename T>
concept AddressPointer =
    __is_pointer(T) && !is_same_v<T, char*> && !is_same_v<T, char const*>;

/// Appends the decimal digits of an integer.
///
/// @tparam T the integer type
/// @param buffer the scratch buffer to append to
/// @param length the bytes used so far, advanced by this call
/// @param value the value to render
/// @note The magnitude is accumulated in `u64`, so the most negative value of a
/// signed type — whose negation does not fit in `T` — needs no special case,
/// and no intermediate overflows.
template<Integer T>
constexpr auto append(Array<char, ARGUMENT_BUFFER_SIZE>& buffer, char& length,
                      T value) noexcept -> Unit
{
    // The sign is a constant: an unsigned instantiation discards the
    // comparison, so the ternary below keeps exactly one live arm.
    bool const negative{!is_unsigned_v<T> && value < T{}};
    u64 magnitude{};
    if constexpr (is_unsigned_v<T>)
    {
        magnitude = static_cast<u64>(value);
    }
    else
    {
        magnitude = negative ? (~static_cast<u64>(value) + 1u)
                             : static_cast<u64>(value);
    }

    // The digits come out of the division back to front, so they are collected
    // here and then appended in the order they are read.
    Array<char, 20> digits{};
    Span<char> const digits_view{digits.data(), digits.size()};
    Span<char> const out{buffer.data(), ARGUMENT_BUFFER_SIZE};
    usize count{0};
    do
    {
        usize const digit{static_cast<usize>(magnitude % 10u)};
        digits_view[count] = static_cast<char>(static_cast<usize>('0') + digit);
        ++count;
        magnitude /= 10u;
    } while (magnitude != 0);

    usize position{static_cast<usize>(length)};
    if (negative)
    {
        out[position] = '-';
        ++position;
    }
    while (count != 0)
    {
        --count;
        out[position] = digits_view[count];
        ++position;
    }
    length = static_cast<char>(position);
    return Unit{};
}

/// Appends one byte.
///
/// @tparam T exactly `char`, so nothing converts into the parameter
/// @param buffer the scratch buffer to append to
/// @param length the bytes used so far, advanced by this call
/// @param value the byte, written as itself and never as a number
/// @note The exact-type constraint is what keeps the overload set meaningful: a
/// plain `char` parameter would also accept `bool`, and a plain `bool`
/// parameter would accept every pointer and every arithmetic type, so
/// `Formattable` would answer true for values nothing here can render.
template<typename T>
    requires is_same_v<T, char>
constexpr auto append(Array<char, ARGUMENT_BUFFER_SIZE>& buffer, char& length,
                      T value) noexcept -> Unit
{
    usize const position{static_cast<usize>(length)};
    Span<char> const out{buffer.data(), ARGUMENT_BUFFER_SIZE};
    out[position] = value;
    length        = static_cast<char>(position + 1);
    return Unit{};
}

/// Appends `true` or `false`.
///
/// @tparam T exactly `bool`, so nothing converts into the parameter
/// @param buffer the scratch buffer to append to
/// @param length the bytes used so far, advanced by this call
/// @param value the flag to render; a numeric rendering of a flag is a defect
/// the reader decodes
template<typename T>
    requires is_same_v<T, bool>
constexpr auto append(Array<char, ARGUMENT_BUFFER_SIZE>& buffer, char& length,
                      T value) noexcept -> Unit
{
    StrView const word{
        value ? StrView{ "true", usize{4}}
          : StrView{"false", usize{5}},
    };
    usize const position{static_cast<usize>(length)};
    Span<char> const out{buffer.data(), ARGUMENT_BUFFER_SIZE};
    for (usize i{0}; i < word.size(); ++i)
    {
        out[position + i] = static_cast<char>(word[i]);
    }
    length = static_cast<char>(position + word.size());
    return Unit{};
}

/// Appends the bytes of a view.
///
/// @param buffer the scratch buffer to append to
/// @param length the bytes used so far, advanced by this call
/// @param text the bytes to copy
/// @pre `text` fits in the remaining space of `buffer`
/// @note Traps when it does not fit: a scratch buffer that silently truncates
/// is the defect the precondition refuses. `format_to` writes a view straight
/// to the sink and never reaches this overload; it exists so every accepted
/// value type has one spelling in `Formattable`.
constexpr auto append(Array<char, ARGUMENT_BUFFER_SIZE>& buffer, char& length,
                      StrView text) noexcept -> Unit
{
    usize const position{static_cast<usize>(length)};
    if (text.size() > ARGUMENT_BUFFER_SIZE - position)
    {
        contract_violation();
    }
    Span<char> const out{buffer.data(), ARGUMENT_BUFFER_SIZE};
    for (usize i{0}; i < text.size(); ++i)
    {
        out[position + i] = static_cast<char>(text[i]);
    }
    length = static_cast<char>(position + text.size());
    return Unit{};
}

/// Appends the address of a pointer as lowercase hexadecimal behind `0x`.
///
/// @tparam T the pointer type; see `AddressPointer`
/// @param buffer the scratch buffer to append to
/// @param length the bytes used so far, advanced by this call
/// @param value the pointer whose bits are rendered
/// @note No padding and no leading zeros: the null pointer is `0x0`, and an
/// address keeps only its significant nibbles, so the rendering says nothing
/// about the target's address width. The bits are read through `bit_cast`, not
/// a `reinterpret_cast`.
template<AddressPointer T>
constexpr auto append(Array<char, ARGUMENT_BUFFER_SIZE>& buffer, char& length,
                      T value) noexcept -> Unit
{
    usize address{bit_cast<usize>(value)};

    Array<char, sizeof(usize) * 2> digits{};
    Span<char> const digits_view{digits.data(), digits.size()};
    Span<char> const out{buffer.data(), ARGUMENT_BUFFER_SIZE};
    usize count{0};
    do
    {
        usize const nibble{address & 0xFu};
        usize const offset{nibble < 10 ? nibble : nibble - 10};
        char const lead{nibble < 10 ? '0' : 'a'};
        digits_view[count] =
            static_cast<char>(static_cast<usize>(lead) + offset);
        ++count;
        address >>= 4u;
    } while (address != 0);

    usize position{static_cast<usize>(length)};
    out[position] = '0';
    ++position;
    out[position] = 'x';
    ++position;
    while (count != 0)
    {
        --count;
        out[position] = digits_view[count];
        ++position;
    }
    length = static_cast<char>(position);
    return Unit{};
}

/// Writes one value to `sink`.
///
/// @tparam S the sink type; see `Sink`
/// @tparam T the value type; see `Formattable`
/// @param sink the destination
/// @param value the value to render
/// @note A `StrView` and a character array are the bytes themselves, so they
/// are written straight to the sink: there is no rendering to compute and a
/// scratch buffer could only copy or truncate them.
template<Sink S, typename T>
constexpr auto write_one(S& sink, T const& value) noexcept -> Unit
{
    if constexpr (is_same_v<T, StrView>)
    {
        sink.write(value);
    }
    else if constexpr (__is_array(T))
    {
        sink.write(StrView{value});
    }
    else
    {
        Array<char, ARGUMENT_BUFFER_SIZE> buffer{};
        char length{0};
        append(buffer, length, value);
        sink.write(StrView{
            Span<char const>{buffer.data(), static_cast<usize>(length)}
        });
    }
    return Unit{};
}

/// The end of the pack: a placeholder with no value left to take.
///
/// @tparam S the sink type; see `Sink`
/// @param sink the destination, which nothing is written to
/// @param index the position that was asked for, which no value has
/// @note Traps, because the only way to reach it is more placeholders than
/// values.
template<Sink S>
constexpr auto write_indexed(S& sink, usize index) noexcept -> Unit
{
    (void)sink;
    (void)index;
    contract_violation();
}

/// Writes the value at position `index`.
///
/// @tparam S the sink type; see `Sink`
/// @tparam T this position's value type
/// @tparam Rest the value types after it
/// @param sink the destination
/// @param index the zero-based position of the value in the call
/// @param value this position's candidate value
/// @param rest the candidates after it
/// @note Selection is by runtime index over a compile-time pack: the format
/// string says which value a placeholder takes, and the format string is data.
template<Sink S, typename T, typename... Rest>
constexpr auto write_indexed(S& sink, usize index, T const& value,
                             Rest const&... rest) noexcept -> Unit
{
    if (index == 0)
    {
        write_one(sink, value);
    }
    else
    {
        write_indexed(sink, index - 1, rest...);
    }
    return Unit{};
}
}  // namespace detail

/// A value `format_to` can render.
///
/// The accepted set is "`detail::append` has an overload for it": an integer of
/// the standard widths, 1, 2, 4 or 8 bytes, `bool`, `char`, a `StrView` — and a
/// character array, which converts to one — and a pointer that is not a
/// character pointer. Not `char const*` (no length is stated, so it is refused
/// rather than scanned) and not `String<N>` (a conversion would be hidden: pass
/// `string.view()`).
///
/// @tparam T the candidate type
template<typename T>
concept Formattable =
    requires(Array<char, detail::ARGUMENT_BUFFER_SIZE>& buffer, char& length,
             T const& value) { detail::append(buffer, length, value); };

/// Formats `args` into `sink`.
///
/// @tparam S the sink type; see `Sink`
/// @tparam Args the value types; each must be `Formattable`
/// @param sink the destination, which may be called any number of times
/// @param format the format string: literal bytes with `{}` where a value goes
/// @param args the values to substitute, one per `{}`
/// @pre the number of `{}` placeholders is exactly `sizeof...(Args)`
/// @pre every `{` is followed by `}`, and no `}` stands alone
/// @note A violated precondition traps through `contract_violation()`, at run
/// time: the format string is data and is not read by the compiler. The runs
/// before the offending byte of the format string have already reached the sink
/// when it fires.
template<typename S, typename... Args>
    requires Sink<S> && (Formattable<Args> && ...)
constexpr auto format_to(S& sink, StrView format, Args const&... args) noexcept
    -> Unit
{
    usize next{0};
    usize literal_start{0};
    for (usize i{0}; i < format.size(); ++i)
    {
        u8 const byte{format[i]};
        if (byte == '{')
        {
            if (i + 1 >= format.size() || format[i + 1] != '}')
            {
                contract_violation();
            }
            if (i > literal_start)
            {
                sink.write(format.substr(literal_start, i - literal_start));
            }
            detail::write_indexed(sink, next, args...);
            ++next;
            ++i;
            literal_start = i + 1;
        }
        else if (byte == '}')
        {
            contract_violation();
        }
    }
    if (format.size() > literal_start)
    {
        sink.write(format.substr(literal_start, format.size() - literal_start));
    }
    if (next != sizeof...(Args))
    {
        contract_violation();
    }
    return Unit{};
}

/// `format_to` and a terminating newline, for a line-oriented console sink.
///
/// @tparam S the sink type; see `Sink`
/// @tparam Args the value types; each must be `Formattable`
/// @param sink the destination
/// @param format the format string, which must not already end in a newline
/// unless the caller wants two
/// @param args the values to substitute, one per `{}`
/// @pre the same two preconditions as `format_to`
template<typename S, typename... Args>
    requires Sink<S> && (Formattable<Args> && ...)
constexpr auto printk(S& sink, StrView format, Args const&... args) noexcept
    -> Unit
{
    format_to(sink, format, args...);
    sink.write(StrView{"\n", usize{1}});
    return Unit{};
}
}  // namespace dreadstd::txt
