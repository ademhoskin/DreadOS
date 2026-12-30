# DreadheadOS

A small freestanding x86-64 kernel in C++23, built and booted by an OCaml CI
harness. Limine hands the kernel a memory map, the boot path turns it into
usable page spans and initializes the frame allocator, and the harness proves
each step in native tests and QEMU.

The kernel uses no libc, no C++ standard library, no exceptions and no RTTI.
Every artifact it needs from a hosted world, including the memory primitives,
is defined in the tree.

## Quickstart

Requires Nix with flakes enabled. Toolchains, QEMU, shellcheck and formatters
come from `flake.nix`.

```sh
./dread build        # debug kernel + harness
./dread run          # build an ISO and boot it in QEMU
./dread test qemu    # run the boot matrix (debug + release)
./dread check        # the commit gate
./dread status       # the gate table, the only status source
```

`./dread` is the only workflow entry point. It works from any directory and
re-execs itself inside the Nix devshell when the OCaml toolchain is not on
`PATH`. The first call builds the OCaml harness at `build/debug/dread`.

## Boot path

```
Limine memmap -> BootRegion[] -> build_usable_map() -> UsableMap
             -> choose a span for the metadata carve
             -> BumpAllocator::take_carve_out()
             -> exclude(map, consumed frames)
             -> KernelMemory::init()
             -> FrameAllocator::attach() -> fill_tables()
```

`dread bootgen` generates the Limine request declarations and linker script
from typed OCaml tables. `kmain()` reads the map and HHDM base through those
generated accessors, builds the sorted, page-aligned `UsableMap`, carves the
frame allocator's metadata out of a bump region, excludes the consumed frames,
and initializes the persistent `KernelMemory` (a `constinit` singleton in
`.bss`) over the remaining spans. The smoke test allocates four distinct
aligned pages, paints each with a distinct byte pattern through the HHDM and
verifies all of them (catching aliasing), frees them, and reallocates to
confirm a zeroed frame before exiting through QEMU's debug port. The design is
in [`docs/memory.md`](docs/memory.md).

The QEMU matrix asserts these serial markers in order:

```
dread: boot ok
dread: memmap ok
dread: mm init ok
dread: test smoke ok
```

## Kernel contract

Kernel translation units compile with `-ffreestanding -fno-exceptions -fno-rtti
-mno-red-zone -mcmodel=kernel -mgeneral-regs-only` and warnings as errors.
The only symbols the kernel may leave undefined are `memcpy`, `memmove`,
`memset`, `memcmp`, `__stack_chk_fail` and `__stack_chk_guard`; the tree defines
all six. `kernel/lib/mem.cpp` compiles with `-fno-builtin` so its loops cannot
turn into calls to themselves.

`arch/x86_64/` is the only place with inline assembly, MSRs, port I/O and
control registers. Arch-free code lives in `kernel/boot/mm/`, `kernel/mm/`,
`kernel/net/`, `kernel/sched/`, `kernel/sys/` and `kernel/lib/`, compiles
hosted and carries native tests. The datapath rules, naming, brace
initialization and conversion policy live in [`docs/cpp.md`](docs/cpp.md) and
[`AGENTS.md`](AGENTS.md).

## Gates

`./dread check` is the commit gate:

| Gate | Proves |
| --- | --- |
| `fmt-check` | clang-format, shfmt, nixfmt and OCaml formatting are clean |
| `style` | using declarations, brace initialization and style scanner rules |
| `tidy` | clang-tidy over the kernel, host and umbrella units |
| `budgets` | every budget row is a recorded number with a unit |
| `harness` | the OCaml harness passes its own tests |
| `host` | arch-free kernel code passes native tests under ASan/UBSan |
| `kernel` | every TU builds with the kernel flags, `nm -u` is empty, no ctors |
| `lint` | shell scripts pass shellcheck |
| `gen --check` | committed boot artifacts match their OCaml tables |

`./dread check-full` adds `qemu`, `shape` and `uapi`. `./dread check-strict`
requires every tier to have proved its claim rather than skipped it. Individual
tiers run with `./dread test <tier>` for `harness`, `budgets`, `host`, `kernel`,
`qemu`, `shape`, `uapi`, `kvm`, `dreadstd` and `boot`.

`./dread status` is authoritative. A gate result is a recorded state plus the
probe that says this checkout can run it.

## Layout

| Path | Contents |
| --- | --- |
| `dreados/kernel/` | kernel sources: `boot/`, `arch/x86_64/`, `mm/`, `lib/`, generated `gen/` |
| `dreados/tests/host/` | native tests for arch-free kernel code |
| `dreados/tests/budgets/` | budget rows and gate thresholds |
| `dreados/tools/` | ISO, link-smoke and artifact scripts |
| `dreadtools/` | OCaml harness: gates, QEMU, budgets, bootgen, style, tidy |
| `dreadstd/` | vendored toolkit with its own tests and gate |
| `external/limine/` | pinned Limine v12.11.1 bootloader and protocol header |
| `docs/` | C++ and OCaml conventions, generator and memory design |
| `CMakePresets.json` | `debug`, `release`, `shape`, `host` and `mutation` presets |
| `flake.nix` | pinned devshell |
| `dread.yaml` | host-only QEMU knobs |

## Harness

The gate interface is:

```sh
dread gates run <tier> [--strict] -- <command...>
dread gates status [--markdown] [--strict]
dread gates require <tier>
```

Exit codes are `0` pass (including `SKIP`), `1` fail, `2` usage and `78` missing
prerequisite. `dreadtools/tools/bridge.sh <preset>` copies the dune-built binary
to `build/<preset>/dread`, the path every workflow subcommand invokes.

`dread bootgen --write` and `dread bootgen --check` render and compare the four
committed boot artifacts from typed OCaml tables:

- `dreados/kernel/gen/limine_requests.hpp`
- `dreados/kernel/gen/limine_requests.cpp`
- `dreados/kernel/gen/linker.ld`
- `dreados/kernel/gen/limine.conf`

The output is deterministic and committed; nothing is generated at build time.
`dread selftest` runs the harness self-checks, and `dune build @runtest` runs
the golden CLI fixtures and integration tests from `dreadtools/`.
