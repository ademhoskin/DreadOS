# DreadheadOS

DreadheadOS is a pre-alpha freestanding x86-64 kernel written in C++23, plus the
OCaml CI harness that builds, boots and gates it. The kernel has no libc, no C++
standard library, no exceptions and no RTTI; the harness is the authority on what
the tree actually proves.

## Layout

| Path | Contents |
| --- | --- |
| `dreados/kernel/` | boot path, `arch/x86_64/` entry and CPU support, `linker.ld`, memory management |
| `dreados/tests/budgets/` | recorded budget rows and each gate's threshold |
| `dreados/tools/` | `mkiso.sh`, `link-smoke.sh`, `artifacts.sh` |
| `dreadtools/` | the OCaml CI harness (`dread`) and its dune project |
| `dreadstd/` | the vendored toolkit; its own `justfile` and gate |
| `external/limine/` | the pinned Limine v12.11.1 bootloader and protocol header |
| `CMakePresets.json` | `debug`, `release`, `shape` and `host` presets |
| `flake.nix` | the pinned devshell |
| `dread.yaml` | host-only knobs (QEMU binary, memory, SMP) |

## Toolchain

Everything runs inside the flake devshell: `nix develop`. It pins clang 23,
OCaml 5.4.1 with dune and ocamlformat, cmake/ninja, qemu, shellcheck,
shfmt and nixfmt. OCaml libraries come from nixpkgs; there is no opam.

`./dread` at the repo root is the only workflow entry point. It works from any
directory and without an outer `nix develop`: when the OCaml toolchain is not
on PATH it re-execs itself inside the flake devshell, the first call builds
the OCaml harness, and then it execs `build/debug/dread` with the given
arguments. No `.envrc` or direnv is involved.

## Gates

`./dread check` is the commit gate: `fmt-check`, `style`, `tidy`, `budgets`,
`harness`, `host`, `kernel`, `lint` and `lint-workflows`. `test host` SKIPs
until host-testable kernel code exists.

- `./dread check-full` adds the QEMU, shape and uapi tiers.
- `./dread check-strict` requires every tier to have proved its claim, not skipped it.
- `./dread status` prints the gate table; `./dread status-md` prints it as Markdown.
- `./dread test qemu`, `./dread test shape`, `./dread test uapi`, `./dread bench latency` and
  `./dread bench uapi-bench` run individual tiers and record their result under `build/gates/`.

`./dread status` is authoritative. A gate result is a recorded state plus the probe
that says this checkout can run it; do not read a pass out of a comment.

## Harness

The interface is `dread gates run <tier> -- <command>`,
`dread gates status [--markdown] [--strict]` and `dread gates require <tier>`.
Exit codes are `0` pass (including `SKIP`), `1` fail, `2` usage and `78` missing
prerequisite. `dreadtools/tools/bridge.sh <preset>` copies the dune-built binary
to `build/<preset>/dread`, the path every workflow subcommand invokes.

Tests: `dread selftest` prints `387 checks (292 unit, 76 parity, 19 repro,
1 skipped)` (output of `dread selftest` in this tree);
`dune build --no-buffer --force @runtest` runs 17 frozen golden CLI fixtures and
the Alcotest integration tests (gates, budgets, workflows, flow, style, tidy,
bootgen). Formatting is `./dread fmt` / `./dread fmt-check` (clang-format,
shfmt and nixfmt); OCaml formatting is `dune fmt`. Shell lint is
`./dread lint` (`bash -n` plus `shellcheck -x`).

`dread bootgen --write` / `--check` regenerates the committed boot plumbing
from typed OCaml tables: `dreados/kernel/gen/limine_requests.{hpp,cpp}`,
`dreados/kernel/gen/linker.ld` and `dreados/kernel/gen/limine.conf`. Hand
edits there are overwritten; `--check` is the staleness gate.

## Status (2026-11-27)

- `./dread check` is green. The M0 kernel gate passes: every TU compiles with the
  kernel flag set, `nm -u` is empty, there are no constructors, the link smoke
  test passes and `artifacts.sh` accepts the image.
- The QEMU tier is opt-in; a smoke boot is recorded PASS (2026-11-24). `shape`
  has a recorded FAIL. Outside the devshell both probe as SKIP because `xorriso`
  is not on `PATH`.
- `host` and `uapi` SKIP. `budgets` passes; most rows are still `0`, meaning
  "not recorded", not a measured zero.
- Pre-alpha: no tier is claimed beyond what `./dread status` records.

## History and contract

The frozen captures in `dreadtools/tests/golden/` are the harness output
contract: parity compares the OCaml binary against them. The old C++-reference
repro script was removed; its regression cases now live in `dread selftest`.

## Known gaps

- There is no CI workflow in this checkout.
- The old `docs/` pages are gone; this README is the current overview.
- `dreados/tools/link-smoke.sh` has an SC2054 finding. It is outside the
  `dreadtools/` shellcheck lane and is not suppressed.
