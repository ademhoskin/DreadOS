# C++ conventions

This consolidates rules already in force. "Gate" means a recorded, machine-checked
result (`./dread status` is the only status source). "Review" means a human or agent
catches it; there is no gate. Nothing here invents a gate.

## Freestanding

The kernel is freestanding: no libc, no C++ standard library, no exceptions, no
RTTI, no TLS, no global constructors. Every kernel TU compiles with
(`dreados/CMakeLists.txt`, gate: `./dread test kernel`):

```
-ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics
-fno-use-cxa-atexit -mno-red-zone -mcmodel=kernel -mgeneral-regs-only
-mstack-protector-guard=global -fstack-protector-strong
-ffunction-sections -fdata-sections -fno-pie -masm=intel
```

plus `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Wundef
-Wformat=2 -Werror`. The stack-protector guard is `global` because the default
canary is TLS-based and there is no TLS.

The kernel defines exactly these and nothing else may be undefined: `memcpy`,
`memmove`, `memset`, `memcmp`, `__stack_chk_fail`, `__stack_chk_guard`. The `mem*`
TU compiles with `-fno-builtin` or a naive memcpy optimises into a call to itself.

`arch/x86_64/` is the only place with inline assembly, MSRs, port I/O and control
registers. Everything else must also compile hosted and carry a host test
(gate: `./dread test host`).

## Naming and formatting

| Thing | Form | Example |
| --- | --- | --- |
| functions, variables | `snake_case` | `frame_count` |
| types, concepts, enumerators | `PascalCase` | `FrameAllocator` |
| members (private) | `m_` prefix | `m_head` |
| member constants | `k_` prefix | `k_capacity` |
| namespace-scope `constexpr` | `SCREAMING_SNAKE_CASE` | `COM1_BASE_ADDRESS` |
| namespaces | `dread::...` closed with `}  // namespace dread` | |

Enforced by clang-tidy naming checks inside `./dread tidy` and `./dread check`. Public
members of an aggregate take no prefix: a config struct has no invariant to
protect.

Every variable declaration is brace-initialized:

```cpp
usize count{0};        // value-init
Port port{.address = COM1_BASE_ADDRESS};  // aggregates name their fields,
                                          // including single-field ones
```

The `=` forms that are not declarations keep the sign: assignments, compound
assignment, `= default`, `= delete`, `= 0`, aliases, enumerators and default
arguments. Namespace alias declarations (`namespace x = y;`) are not variable
declarations and keep `=`; the scanner excludes them. Gate: `./dread style` flags
`T x = v;` in every `.cpp` and `.hpp`
(headers included for this rule only), and clang-tidy requires designated
initializers for aggregates.

Headers never write `using`, not even scoped ones: every includer must see the
same file, so headers spell names fully qualified. The one exception is
`dreadstd/include/dreadstd/prelude.hpp`, which is force-included into every
consumer TU through CMake `-include` and a target precompiled header, and
exposes the curated dreadstd names at global scope so kernel and host code can
write them unqualified. In `.cpp` files those names are never re-declared with
`using`; any other `using` declaration sits at the narrowest scope covering all
its uses, sorted case-insensitively. `using namespace` is never allowed. Gate:
`./dread style` enforces the using rules over `.cpp` files only (the scanner's
`in_scope` accepts `.hpp` findings only for the copy-init rule). It flags a
`.cpp` `using` that names a prelude name when spelled fully qualified with
`dreadstd::` (optionally with a leading `::`); alias-qualified spellings are
not resolved. A `using` in a header is caught by review, not by the gate.

80 columns, Allman braces, pointers left (`u8* p`). Gate: `./dread fmt-check`
(clang-format).

Comments: minimize; a comment earns its place or it does not exist. Comment the
why, not the what. Three lines is the ceiling for an inline comment. Never
narrate history, never explain the language, never leave commented-out code.
Review: no gate counts comment lines.

## Conversions

This section is the new emphasis. The policy below is **not yet gated**; today it
is enforced by review only. Current state: hundreds of `static_cast<` sites
across `dreadstd/` + `dreados/`, overwhelmingly in dreadstd and overwhelmingly
integer-to-integer width changes, which is exactly what `narrow` and
`narrow_cast` exist to replace. The census moves with every concurrent change,
so it is left qualitative here; run the grep before quoting a number.

The ladder, best first:

1. **A typed literal or designed-in constructor.** Most casts exist to give a
   literal a width. Write the width at the literal instead:

   ```cpp
   usize count{4};       // not static_cast<usize>(4)
   u64 mask{};           // zero of the right width
   checked_add<u8>(x, y) // same-type operands, no cast
   ```

2. **`narrow<T>(v)`** when the range is checked: returns `Result<To, NarrowError>`
   and `[[nodiscard]]` forces the caller to handle `OutOfRange`. Comparisons run
   in a 64-bit type, so no intermediate wrap can turn a failure into a success.

   ```cpp
   auto len = narrow<u16>(raw_length);
   if (!len) { return ...; }
   ```

3. **`narrow_cast<T>(v)`** when the range proof is local and written down next
   to the call. It is a `static_cast` with an honest name and truncates silently,
   which is its purpose:

   ```cpp
   // len <= u16 max: checked above
   auto len = narrow_cast<u16>(raw_length);
   ```

4. **`static_cast`** reserved for: pointer/integer conversion at an ABI or
   hardware boundary, enum to its underlying type, `void*` round-trips,
   user-defined conversion operators, and the implementation of `narrow`,
   `byte_cast` and the bit helpers themselves.

   A numeric literal carries its type: never cast a literal, write `T{...}`
   (or `narrow_cast<T>(literal)` when the value deliberately truncates).

**Policy (review, not gate): a cast inside the datapath, or an unchecked length
conversion of a value that came off a packet or a device, is a review finding,
not a style nit.** The datapath never allocates, never takes a `Mutex`, never
faults, never formats; a truncating cast there is how a length becomes a buffer
overrun. `-Wconversion -Wsign-conversion -Werror` (gate) already forces every
implicit narrowing to be explicit, so the cast keyword is the review surface.

`reinterpret_cast` is for MMIO windows, descriptor rings, frame headers and
register overlays, and for the implementation of `byte_cast`: the places where
the underlying object really is a byte buffer. It has no type checking, so it
is gated: `./dread style` flags `reinterpret_cast<` on every site outside the
allowlist `dreadstd/include/dreadstd/core/byte_cast.hpp`,
`dreados/kernel/arch/x86_64/`, `dreadstd/tests/`, `dreados/tests/` and
`dreadstd/bench/` (gate, not review). clang-tidy's `pro-type-reinterpret-cast`
exclusion is scoped to that job. No 128-bit division, no VLAs.

## Error handling

`Result<T, E>` is the only fallible return type: no sentinels, no out-parameters
plus `bool`, no `-errno`. It never allocates and never throws; arms must be
trivially copyable. Every fallible function is `[[nodiscard]]`, so a discarded
result is a compile error.

`value()` on an error and `error()` on a value trap through
`contract_violation()`: a trap with a PC beats reading the inactive arm.
`contract_violation()` is for a violated precondition; `unreachable()` is only
for a path already proven impossible, and a false promise miscompiles silently.
`DREADSTD_DEBUG_ASSERT` compiles out under `NDEBUG`, so it is never the check for
a shipped-kernel precondition; that is a `@pre` plus an explicit
`contract_violation` call.

Every primitive states what it does **not** catch, in the header's `@unc` block
(see below). Arithmetic is `checked_*` (Result) or `wrapping_*` (defined wrap);
accidental wraparound has no name in this tree.

## Doc comments

Doxygen `///` with `@file`, `@brief`, `@tparam`, `@param`, `@return`, `@note`,
`@pre`, `@post`, and `@unc` for the uncertainty block: what the primitive does
not catch. Implementation notes go in plain comments; the doc block carries the
contract. Review only.

## Atomics

Atomics live in `dreadstd/sync/atomic.hpp` and are built on compiler builtins,
not `<atomic>`. Lock freedom is asserted for the widths a kernel puts in an
atomic, so no libatomic call can appear. Atomic operations are not `constexpr`;
a `static_assert` cannot read one. Memory ordering is explicit at each call
(`Order`), never the default. Gate: `./dread test host` runs `test_atomic.cpp`,
`tsan_sync.cpp` and the codegen probes.

## Datapath rules

The datapath runs on an isolated CPU that takes no tick, no IPI and no interrupt.
It never allocates, never takes a `Mutex`, never faults, never formats, and makes
no syscalls. A `Spinlock` section is bounded and contains no calls except leaf
helpers. A per-CPU pointer is only valid inside a `preempt_guard`. Review plus
the latency gates (`./dread bench latency`, budgets under `dreados/tests/budgets/`);
a budget row is a number, never an adjective.

## Headers and TUs

`#pragma once`, includes sorted, no `<cstdint>`/`<cstddef>`: the widths come from
`dreadstd/core/widths.hpp` (`__UINT8_TYPE__` and friends, which survive
`-nostdinc++`). `arch/x86_64/` is the only TU set with privileged intrinsics.
Every arch-free source compiles hosted. `HeaderFilterRegex: '(kernel|user)/.*'`
scopes clang-tidy to the kernel's own headers. No `NOLINT`, ever; a wrong check
is excluded in `.clang-tidy` with the reason above the exclusion. Gate:
`./dread tidy` (under `nix develop`).

## Tests and how to run them

| Tier | What | Command |
| --- | --- | --- |
| host | arch-free code, native doctest, ASan/UBan option | `./dread test host` |
| kernel-flag compile | every kernel TU with the flag set, `nm -u` empty, no ctors | `./dread test kernel` |
| QEMU | boot matrix, debug + release, serial assertions | `./dread test qemu` |
| shape | `-icount` forwarding budget, deterministic | `./dread test shape` |
| uapi | the user-facing contract tier | `./dread test uapi` |
| latency | wakeup jitter, forward rate (KVM) | `./dread bench latency` |

Inside `./dread check`: `fmt-check`, `style`, `tidy`, `budgets`, `harness`,
`host`, `kernel`, `lint` and `bootgen --check`. `./dread
check-full` adds `test qemu`, `test shape` and `test uapi`; `./dread
check-strict` requires every tier to have proved its claim, not skipped it.
`bench latency` and `bench uapi-bench` are standalone tiers outside both.
`./dread status` is authoritative. Tests are written from the spec before
the implementation (TDD), and death tests fork and die by signal
(`DOCTEST_CONFIG_NO_POSIX_SIGNALS`), so do not run them under a debugger's
signal interception.
