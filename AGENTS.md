# DreadheadOS — working agreement

The global two-lane agreement applies here. This file adds what is specific to this
repository. Read [`README.md`](README.md) before arguing about the what.

## Priorities

In this order, and the order is the tie-break:

1. **Correctness.** No UB, no silent truncation, no unchecked failure path reachable
   from a device, a packet or the shell. A fast wrong answer is a bug.
2. **Latency and throughput.** No allocation, no sleeping lock, no formatted output and
   no syscall on the datapath. Measure before optimizing; a claim without a number or a
   gate is a comment.
3. **Simplicity.** No abstraction with one caller, no framework, no dependency that
   saves ten lines. Simplicity yields to the two above, never the reverse.

The datapath is not "the fast path" because it is high priority. It is the fast path
because it runs on an isolated CPU that takes no tick, no IPI and no interrupt.

## Division of labour

**The user writes the kernel.** Boot, arch, memory management, scheduler, drivers, the
network stack, syscalls — the logic and the invariants are the user's. A header or
function shape is a design decision, not a chore.

**Agents write the boilerplate.** Concretely:

- test suites, fixtures, expected-value tables, the QEMU harness
- build plumbing: `CMakeLists.txt`, `CMakePresets.json`, `justfile`, linker script,
  ISO tooling, CI files, clang-format/tidy config
- generated artifacts and data tables (ACPI table dumps, checksum tables)
- mechanical work: renames, formatting, include hygiene, doc tables

Not boilerplate, do not hand to an agent: the concurrency model, the allocator, the
scheduler, the ring shape, the packet path, anything that decides a trade-off.

**Flow.** Trunk-based: every change lands on `main`, which tracks and pushes to
`origin/main`. No feature branches, no merge commits, no git-flow. Agents do their work in
their own worktree off `main` and the result is brought over to the local main checkout,
where it is committed and pushed; all of it points at `origin/main` in the end. TDD is the
loop: spec, failing test, implement, green, commit. The tree is clean between tasks.

## The red → green split

1. **Agree the spec.** Signature, semantics, context rules (which lock, which context,
   may it sleep, may it allocate), and the proof command. Written down before anything
   runs.
2. **Agent writes the tests from the spec, not from the code.** They start red.
3. **User implements until green**, and may change the spec — in which case the tests are
   re-derived, not patched.
4. **The gate runs, then the commit.** Agents do not commit and do not update status.

If the user is implementing, do not implement in parallel.

## Gates

Intended names; `./dread check` depends on all of them except the nightly lanes.

```sh
./dread check        # host tests, fmt, tidy, kernel-flag compile, nm -u, no ctors
./dread test host    # native tests for arch-free code, seconds
./dread test qemu    # boot matrix, debug + release, serial assertions
./dread test shape   # -icount forwarding budget, deterministic
./dread bench latency  # wakeup jitter and forward rate; KVM nightlies
./dread iso          # Limine hybrid ISO
./dread run          # QEMU with the ISO, local loop
```

`./dread` is the only workflow entry point; it enters the devshell itself when
the OCaml toolchain is missing and builds the harness on first use.
`./dread --help` lists every subcommand.

A claim without a gate is a comment. Budgets are numbers in
`dreados/tests/budgets/*.txt`, never adjectives.

## Kernel code rules

- Freestanding: no libc, no C++ standard library, no exceptions, no RTTI, no
  `operator new`, no TLS, no global constructors. In the kernel build every TU compiles
  with `-ffreestanding -fno-exceptions -fno-rtti -mno-red-zone -mcmodel=kernel
-mgeneral-regs-only`. The arch-free sources compile hosted, without the kernel flag
  set, for the host tier.
- The kernel defines exactly these and nothing else may be undefined: `memcpy`,
  `memmove`, `memset`, `memcmp`, `__stack_chk_fail`, `__stack_chk_guard`.
  `-mstack-protector-guard=global` is mandatory; the default canary is TLS-based.
  The `mem*` TU compiles with `-fno-builtin`.
- `arch/x86_64/` is the only place with inline assembly, MSRs, port I/O and control
  registers. Anything else must also compile hosted and carry a host test.
- The datapath never allocates, never takes a `Mutex`, never faults, never formats.
  A `Spinlock` section is bounded and contains no calls except leaf helpers.
- A per-CPU pointer is only valid inside a `preempt_guard`.
- Every variable declaration is brace-initialized: `T x{v};` and value-init
  `T x{};`, never `T x = v;`. Aggregates name their fields in braced inits.
  The `=` forms that are not declarations keep the sign: assignments, compound
  assignment, `= default`, `= delete`, `= 0`, aliases, enumerators and default
  arguments.
- No 128-bit division, no VLAs, no recursion past a documented bound, no virtual call on
  the packet path.
- **No `NOLINT`, ever.** If a check is wrong here, exclude it in `.clang-tidy` with the
  reason written above the exclusion.
- C++23, clang 23 from the devshell, 80 columns, Allman braces, pointers left.
- A `using` declaration goes at the narrowest scope that covers all of that name's uses
  in the file: inside the single function body that needs it, in the enclosing namespace
  block when several functions there need it, and at file scope only when the name is
  used across more than one namespace block. This applies to `.cpp` files only —
  **headers never write `using`, not even scoped ones**; they spell names fully
  qualified so every includer sees the same file.
  `dreadstd/include/dreadstd/prelude.hpp` is the one header that may write `using`:
  it is force-included into every consumer TU, and the names it exposes are written
  unqualified in `.cpp` files and must not be re-declared with `using`. Every other
  name keeps the narrowest-scope rule, and all other headers never write `using` and
  spell names fully qualified. Headers never write `using namespace`.
- Naming: `snake_case` functions and variables, `PascalCase` types/concepts/enumerators,
  `m_` members, `k_` member constants, `SCREAMING_SNAKE_CASE` namespace-scope
  `constexpr`, `namespace dread::...` closed with `}  // namespace dread`.
- Every primitive states what it does **not** catch.

## Harness code rules

The CI harness is not kernel code, and the freestanding C++ rules above do not
apply to it.

- OCaml 5.4.1, built with dune from `dreadtools/`. Libraries come from the pinned
  devshell; there is no opam and no vendored OCaml dependency.
- `ocamlformat` is mandatory and pinned by `dreadtools/.ocamlformat`;
  `dune build @fmt` is part of `./dread fmt-check`.
- The binary contract is unchanged: dune builds
  `dreadtools/_build/default/bin/dread.exe`, `dreadtools/tools/bridge.sh <preset>`
  installs it at `build/<preset>/dread`, and the exit codes stay `0` pass
  (including `SKIP`), `1` fail, `2` usage, `78` missing prerequisite.
- `compile_commands.json` omits the include directories the nix cc-wrapper
  injects, so `clang-tidy` is not wrapped and the harness probes the compiler's
  own search list. That probe needs the devshell, which is why `./dread tidy` runs
  under `nix develop`.

## Where things live

- `README.md` — the current overview, layout and status entry point.
- `docs/cpp.md` and `docs/ocaml.md` — the C++ and OCaml convention documents; read them instead of re-deriving style and conversion rules.
- `docs/generators.md` — the design doc for generated artifacts: what `dread bootgen` builds today and the proposed `dread schema` IDL.
- `docs/memory.md` — the design doc for the persistent memory state: the boot handoff, `KernelMemory` and the `FrameAllocator`.
- `dread gates status` — the only status source. Do not mirror status elsewhere.
- `dreados/kernel/` — boot, arch and memory management; drivers and the network stack as they land.
- `dreados/tests/budgets/` — the recorded budget numbers and each gate's threshold.
- `dreados/tests/host/` — native tests, run on every commit (when present).
- `dreadtools/` — the OCaml CI harness: gate table, QEMU, benchmark parsing.
- `dreadstd/` — the vendored toolkit, which carries its own gate.
- `external/limine/` — the pinned Limine bootloader.

## Never

- Commit, push, tag or open a PR unless asked.
- Run destructive commands or rewrite history without explicit confirmation.
- Claim a rate, a latency or a correctness property that no gate verified.
- Put secrets in files, logs, docs or commits.
