#pragma once

/// @file reg.hpp
/// @brief Bit fields and read-modify-write access to a device register.
///
/// A register is a word shared by several named values. `Field<Offset, Width>`
/// turns one of them into three `constexpr` operations, `mask`, `extract` and
/// `encode`, so the shift is written once at a type and a width that does not
/// fit the word is a compile error rather than a mask that wraps. A field is
/// word-agnostic: the width comes from the register it is applied to, so one
/// `Field<3, 5>` works in a `u8` and in a `u64`. `Register<T>` is the register
/// at an address, at any `Mmio` width, with `read`, `write` and a `modify` that
/// reads the word, replaces one field and writes it back.
///
/// The read-modify-write is not atomic and not locked: another CPU or the
/// device can land between the read and the store and its bits are overwritten,
/// and `Order` orders each access, not the pair. A register shared between
/// software agents needs an external lock around the whole modify; one the
/// device also writes needs the device's handshake.
///
/// @unc A field that overlaps another: `Field<0, 4>` and
/// `Field<2, 4>` both compile and `modify` on one clobbers the other, because
/// two types cannot see each other. A register whose fields do not cover the
/// word, or whose reserved bits must be written as zero, is the register
/// table's job, not this type's. Whether the device tolerates a read at all --
/// a read-to-clear register returns a different value on every read -- is not
/// modelled. And `modify` validates only the field value; it does not check
/// that the read succeeded, which on MMIO there is no way to report anyway.

#include <dreadstd/core/contract.hpp>
#include <dreadstd/core/detail/traits.hpp>
#include <dreadstd/core/nums.hpp>
#include <dreadstd/core/unit.hpp>
#include <dreadstd/core/widths.hpp>
#include <dreadstd/io/mmio.hpp>
#include <dreadstd/sync/atomic.hpp>

namespace dreadstd::io
{
using dreadstd::core::UnsignedInteger;
using dreadstd::core::contract_violation;
using dreadstd::core::detail::is_unsigned_v;
using dreadstd::core::u32;
using dreadstd::core::Unit;
using dreadstd::sync::Order;
/// One bit field of a register.
///
/// The three operations are `static` and `constexpr`, so a caller can use them
/// in a `static_assert` and the compiler folds them into the surrounding mask.
/// Each takes the register's word type, so the field carries no width of its
/// own: the bound is checked at the moment it is applied.
///
/// @tparam Offset the bit position of the field's least-significant bit
/// @tparam Width the number of bits in the field
///
/// @note `Offset + Width` is a `static_assert` inside every operation, against
/// the word type it was called with, so a field that leaves that word fails at
/// the call site rather than producing a mask that wraps. `Width` may equal the
/// whole word, which is the case the shift guard exists for.
template<u32 Offset, u32 Width> class Field
{
public:
    static_assert(Width >= 1, "a field is at least one bit wide");

    /// The field's least-significant bit position.
    static constexpr u32 k_offset{Offset};

    /// The field's width in bits.
    static constexpr u32 k_width{Width};

    /// @tparam Word the register word type
    /// @return the word bits the field occupies, already shifted into position
    template<UnsignedInteger Word>
    [[nodiscard]] static constexpr auto mask() noexcept -> Word
    {
        static_assert(fits<Word>(),
                      "offset + width must fit the register word");
        constexpr unsigned bits{sizeof(Word) * 8u};
        if constexpr (Width == bits)
        {
            return static_cast<Word>(~Word{0});
        }
        else
        {
            return static_cast<Word>(
                static_cast<Word>((Word{1} << Width) - Word{1}) << Offset);
        }
    }

    /// @tparam Word the register word type
    /// @param word the register value
    /// @return the field's bits, right-aligned in `Word`
    template<UnsignedInteger Word>
    [[nodiscard]] static constexpr auto extract(Word word) noexcept -> Word
    {
        static_assert(fits<Word>(),
                      "offset + width must fit the register word");
        return static_cast<Word>(
            (static_cast<usize>(word) & static_cast<usize>(mask<Word>())) >>
            Offset);
    }

    /// Places a value into the field's bit positions.
    ///
    /// @tparam Word the register word type
    /// @param value the field value, already of the register's width
    /// @return `value` shifted to `k_offset`, with the rest of the word zero
    /// @pre `value <= max_value<Word>()`; a wider value has no representation
    /// in the field
    /// @note Enforced: an out-of-range value traps through
    /// `contract_violation`, because silently dropping the high bits is the
    /// truncation this library refuses. A compile-time call with an
    /// out-of-range value cannot be a constant expression.
    template<UnsignedInteger Word>
    [[nodiscard]] static constexpr auto encode(Word value) noexcept -> Word
    {
        static_assert(fits<Word>(),
                      "offset + width must fit the register word");
        if (value > max_value<Word>())
        {
            contract_violation();
        }
        return static_cast<Word>(static_cast<Word>(value << Offset) &
                                 mask<Word>());
    }

    /// @tparam Word the register word type this field is being applied to
    /// @return whether the field fits that word
    /// @note Public so a caller can write the same check a register does; the
    /// operations above assert it anyway.
    template<UnsignedInteger Word>
    [[nodiscard]] static constexpr auto fits() noexcept -> bool
    {
        return Offset + Width <= sizeof(Word) * 8u;
    }

private:
    /// @tparam Word the register word type
    /// @return the largest value the field can hold, right-aligned
    template<UnsignedInteger Word>
    [[nodiscard]] static constexpr auto max_value() noexcept -> Word
    {
        return static_cast<Word>(mask<Word>() >> Offset);
    }
};

/// A word a register can be: one, two, four or eight bytes, and unsigned.
///
/// The unsigned part is not a style preference: `modify` complements a mask and
/// shifts a value into place, and on a signed word both are either
/// implementation-defined or undefined. `Mmio<T>` accepts a signed width
/// because reading one is merely unusual; a register is masked, so it does not.
///
/// @tparam T the candidate type
template<typename T>
concept RegisterWord = MmioValue<T> && is_unsigned_v<T>;

/// A device register with explicit-ordering access.
///
/// @tparam T the register word; see `RegisterWord` -- one, two, four or eight
/// unsigned bytes
///
/// @note `modify` is a read followed by a write, not an atomic or locked
/// operation; see the `@file` block.
template<RegisterWord T> class Register
{
public:
    /// Wraps a mapped register.
    ///
    /// @param access the register access handle
    constexpr explicit Register(Mmio<T> access) noexcept : m_access{access}
    {
    }

    /// Reads the register once.
    ///
    /// @param order the fencing for the read
    /// @return the value the register held
    [[nodiscard]] auto read(Order order) const noexcept -> T
    {
        return m_access.load(order);
    }

    /// Writes the whole register once.
    ///
    /// @param value the word to write
    /// @param order the fencing for the write
    auto write(T value, Order order) noexcept -> Unit
    {
        return m_access.store(value, order);
    }

    /// Replaces one field and writes the word back.
    ///
    /// Reads the register with `order`, clears `F`'s bits, ORs in the encoded
    /// `value`, and stores the result with the same `order`.
    ///
    /// @tparam F the field; a `Field<Offset, Width>` that fits this register
    /// @param order the fencing for both accesses
    /// @param value the field value; must fit in `F`
    /// @pre `value` fits in `F`, enforced by `F::encode`
    /// @note Not atomic and not locked: a concurrent writer between the read
    /// and the write loses its update. See the `@file` block.
    template<typename F> auto modify(Order order, T value) noexcept -> Unit
    {
        static_assert(F::template fits<T>(),
                      "the field must fit the register word");
        T const word{
            static_cast<T>(
                (read(order) & static_cast<T>(~F::template mask<T>())) |
                F::template encode<T>(value)),
        };
        write(word, order);
        return Unit{};
    }

private:
    Mmio<T>
        m_access;  ///< the register; the mapping asserts the address is valid
};
}  // namespace dreadstd::io
