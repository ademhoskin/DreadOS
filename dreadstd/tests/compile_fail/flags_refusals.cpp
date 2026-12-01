// Compile-fail evidence for flags.hpp's refusals.
//
// The type is defined as much by what it refuses as by what it offers: no
// conversion to or from the word, no word arithmetic, no complement, no
// truthiness, no comparison against a number, no mixing of two enumerations.
// No passing test can prove an expression is rejected -- a TU that compiles
// says nothing about a call that must not -- so this file is compiled
// *expecting failure*. `just ctest` builds it once per guard via the CMake loop
// and treats the compiler's refusal as the pass: `WILL_FAIL` inverts the exit
// status.
//
// Exactly one `CASE_*` macro is defined per test run, so each refusal is proven
// on its own rather than the first one masking the rest. Delete a constraint
// and one of these compiles; ctest then fails.

#include <dreadstd/core/flags.hpp>

namespace
{
enum class Perm : unsigned
{
    read  = 1u,
    write = 2u
};

enum class Reg : unsigned char
{
    on = 1u
};

enum class SignedBits : int
{
    bit = 1
};

struct NotAnEnum
{
    int payload;
};
}  // namespace

auto main() -> int
{
    using dreadstd::core::Flags;
#if defined(CASE_FLAGS_NOT_AN_ENUM)
    // An integer cannot be a flag enumeration.
    return static_cast<int>(Flags<int>::from_bits(1u).any());
#elif defined(CASE_FLAGS_SIGNED_UNDERLYING)
    // A mask that can be negative contradicts what the type is for.
    return static_cast<int>(Flags<SignedBits>{SignedBits::bit}.any());
#elif defined(CASE_FLAGS_CLASS_TYPE)
    // Nor can a class type.
    return static_cast<int>(Flags<NotAnEnum>{}.any());
#elif defined(CASE_FLAGS_MIXED_ENUMS)
    // Two enumerations never combine, whichever side the conversion is on.
    return static_cast<int>(
        (Flags<Perm>{Perm::read} | Flags<Reg>{Reg::on}).any());
#elif defined(CASE_FLAGS_COMPARE_WORD)
    // The word is not a number to compare against.
    return static_cast<int>(Flags<Perm>{} == 3u);
#elif defined(CASE_FLAGS_SHIFT)
    // A set is not an integer to shift.
    return static_cast<int>((Flags<Perm>{} << 2u).any());
#elif defined(CASE_FLAGS_ARITHMETIC)
    // Nor to add.
    return static_cast<int>((Flags<Perm>{} + Flags<Perm>{}).any());
#elif defined(CASE_FLAGS_COMPLEMENT)
    // There is no all-mask, so there is no complement: `without` is the
    // spelling.
    return static_cast<int>((~Flags<Perm>{}).any());
#elif defined(CASE_FLAGS_BOOL)
    // No `operator bool`: the question is `any()` or `none()`.
    return static_cast<int>(static_cast<bool>(Flags<Perm>{}));
#elif defined(CASE_FLAGS_IMPLICIT_OUT)
    // The only exit is the named accessor.
    return static_cast<int>(static_cast<unsigned>(Flags<Perm>{}));
#elif defined(CASE_FLAGS_IMPLICIT_IN)
    // A word cannot arrive without naming a boundary.
    return static_cast<int>(Flags<Perm>{3u}.any());
#elif defined(CASE_FLAGS_MIXED_PACK)
    // The pack constructor takes enumerators of `E` and nothing else.
    return static_cast<int>(Flags<Perm>{Perm::read, 1u}.any());
#elif defined(CASE_FLAGS_WORD_OPERAND)
    // The mixed operators take an enumerator, not the underlying word.
    return static_cast<int>((Flags<Perm>{} | 3u).any());
#else
#error "define exactly one CASE_* macro: this file only exists to fail"
#endif
}
