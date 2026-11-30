# OCaml conventions (the `dreadtools/` harness)

The CI harness is not kernel code: the freestanding C++ rules do not apply here.

## Toolchain

OCaml 5.4.1 with dune, from the pinned flake devshell (`nix develop`). Libraries
come from the pinned devshell; there is **no opam and no vendored OCaml
dependency**. If a feature seems to need a library the devshell does not pin,
that is a design question, not an `opam install`.

`ocamlformat` is mandatory and pinned by `dreadtools/.ocamlformat` (currently
`version=0.29.0`). `dune build @fmt` runs inside `./dread fmt-check`. Never format
by hand.

## Doc comments

Every `.mli` member carries an odoc comment, `(** ... *)`, and markup is
bracketed: `[to_int]`, `[Error]`, `{!Error}` for links. The comment states the
contract, including exit codes and what the function does not catch; plain
`(* ... *)` notes in the `.ml` are for implementation rationale. See
`dreadtools/lib/error.mli` and `dreadtools/lib/style.mli` for the house style.

## Binary and exit-code contract

dune builds `dreadtools/_build/default/bin/dread`; the executable name is
`dread`, so `bin/dread.ml` is its main module and all dispatch lives in
`Main`. `dreadtools/tools/bridge.sh <preset>` installs it at
`build/<preset>/dread`, the path every justfile recipe invokes.

Exit codes are the whole contract a recipe sees and must not change:

| Code | Meaning |
| --- | --- |
| `0` | pass, including `SKIP` |
| `1` | the gate ran and disproved its claim |
| `2` | usage error (unknown flag, broken invocation) |
| `78` | missing prerequisite (`EX_CONFIG`) |

A gate that skipped is a success; a gate that disproved its claim is not; a
missing prerequisite is told apart from a broken invocation. Ordinary failures
raise `Error.Tool_error of exit_code * string`, the only exception expected to
escape; anything else reaching the top is a bug and is reported as an internal
error with exit 2.

## Error discipline in code

Return or raise through the `Error` module, never by printing and exiting ad
hoc. Never conflate the codes: `Usage` is the caller's mistake, `Missing` is the
machine's, `Fail` is the gate's verdict. A gate result is a recorded state plus
the probe that says this checkout can run it; do not read a pass out of a
comment.

## Determinism for generators

A generator (for example `bootgen`) must produce byte-identical output for the
same input: no timestamps, no absolute paths, no environment-dependent ordering,
no map iteration order leaks. The committed output is the contract: for
`bootgen` it is the generated files under `dreados/kernel/gen/`, checked by
`bootgen --check` inside the `bootgen-check` gate; for CLI fixtures it is the
frozen captures in `dreadtools/tests/golden/`, which parity compares the binary
against. A `--check` mode verifies and names every stale file and exits `1` on
drift, `0` on match; it never regenerates as a side effect of a check.

## Layout and how to add code

```
dreadtools/bin/        dread.ml (main module) + main.ml (dispatch)
dreadtools/lib/        one command area per pair: gates, budgets, bootgen,
                       qemu, style, tidy, workflows, proc, parsed, text,
                       bench, error, tree, netsock
dreadtools/tests/      golden fixtures, integration/, selftest.ml
```

The modules are deliberately unwrapped (`(wrapped false)`); `Error`, `Tree`,
`Proc` and `Parsed` are the foundation and each command module is a sibling on
top.

To add a library module: write the `.mli` first with odoc on every member, then
the `.ml`, add the module name to `lib/dune`, format with `dune fmt`.

To add a test: unit checks go in `tests/selftest.ml` (surfaced by
`dread selftest`); frozen CLI fixtures go in `tests/golden/` with their
`.exit`, `.stdout`, `.stderr` captures; behavioural tests go in
`tests/integration/` (Alcotest). Run `dune build --no-buffer --force @runtest`
and `dread selftest`.

To add a subcommand: add a dispatch arm in `bin/main.ml`, a sibling module in
`lib/` with its `.mli`, parse flags the existing way (unknown flag = `Error.usage`,
exit 2), and record the fixture. Keep the exit-code table above intact.

## Never

Do not add an opam dependency, do not change the binary path or exit codes, do
not make golden output environment-dependent, and do not bypass `bridge.sh` by
invoking `_build` paths from recipes.
