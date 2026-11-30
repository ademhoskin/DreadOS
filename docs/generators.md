# Generated artifacts: design

Status for what is built and gated lives in `dread gates status` (and
`./dread status`), not in this document. This doc states the design and links out;
it copies no gate result.

## Problem

Two kinds of truth in this repository must never be re-typed by hand. The first
is boot plumbing: the Limine request declarations, the linker script and the
boot configuration are each a table of facts (a request id, a section, an
alignment, a menu entry) that used to exist only as prose in a generated file,
so every change meant editing output by hand and hoping nothing else needed the
same edit. The second kind is wire and register layout: packed records whose
byte layout is a contract between the kernel and something outside it (a boot
handoff, an on-disk structure, a device). Today those are hand-written structs
plus scattered `static_assert`s, and nothing forces a layout change to be
re-checked everywhere it matters.

The generator design answers the first kind and is built. This doc also
proposes the design for the second kind, as a next capability, not built.

## What is built

`dread bootgen` (`dreadtools/lib/bootgen.mli`, dispatched from
`dreadtools/bin/main.ml`) is one command with several emitters over typed OCaml
tables. Each emitter is a record: a name, a committed relative path, and a
`render : unit -> string` that is a pure function of its table. The current
emitters produce exactly the four files under `dreados/kernel/gen/`:
`limine_requests.hpp`, `limine_requests.cpp`, `linker.ld` and `limine.conf`.
Each generated file starts with a provenance banner naming the command and its
path, wrapped by clang-format where it exceeds the column limit. When a new
artifact lands, it lands as a new emitter and a new table, not as prose edits
to an existing file.

Determinism is a stated contract, not an accident: fixed ordering, LF line
endings, exactly one trailing newline, no timestamps, no absolute paths, no
locale or environment input. `--write` renders and overwrites the committed
outputs; `--check` (the default) renders, compares bytes, and names every stale
file. Outputs are committed files; nothing is generated at build time.
`./dread gen` is `bootgen --write`, `./dread gen --check` is `bootgen --check`,
and `./dread check` runs that check plus `tidy-umbrella --check` for the
umbrella units, so a table edit
without a matching committed output fails the commit gate.

The conventions behind this are in `docs/ocaml.md` (determinism, exit codes,
how to add a subcommand).

## Goals

Checkable claims for the built part:

1. Every generated file under `dreados/kernel/gen/` has a table in
   `dreadtools/lib/bootgen.ml` and an emitter in `Bootgen.emitters`, and no
   generated file is edited by hand.
2. `dread bootgen --check` exits `0` on a clean tree and names every stale file
   on a drifted one (exit codes per `docs/ocaml.md`).
3. Rendering the same table twice yields byte-identical output, on any machine
   in the devshell.
4. No build recipe (CMake, justfile, dune) invokes a generator; generation
   happens only through `dread bootgen`.

Goals for the proposed IDL (`dread schema`), each checkable when built:

5. A layout change that alters `sizeof` or any field offset fails to compile,
   via generated `static_assert(sizeof(...)==...)` and
   `static_assert(offsetof(...)==...)` lines, rather than compiling silently.
6. Every field's byte order is written in the table; encode and decode produce
   identical bytes on any host, and the generated layout hash changes when any
   layout fact changes.
7. One table per artifact: adding a record is a table row plus a committed
   generated file, the same shape as bootgen.
8. Generated encode/decode are `constexpr`, return `Result<_, SchemaError>`,
   and reject truncation and out-of-domain values; a generated test exercises
   golden byte vectors and the failure cases at compile time where possible.

## Non-goals

- No build-time generation. The committed file is the artifact; the build never
  runs a generator.
- No reflection in the kernel. Generated C++ is plain code a freestanding TU
  can compile; nothing inspects types at runtime.
- No inventing a kernel ABI. The IDL describes records that already exist as
  contracts (Limine handoff, on-disk or device layouts); it does not define new
  wire formats for their own sake.
- No tagged unions in v1. Fixed-layout records only; a union-shaped need is a
  separate design.
- No generic runtime schema parser linked into the kernel. The table lives in
  OCaml; the kernel sees only generated C++.

## Design (proposal: `dread schema`)

The OCaml side grows a typed table per record, mirroring bootgen's shape: a
record type is a list of fields, each field naming a primitive (`u8`..`u64`,
`i8`..`i64`, `bool`), a fixed-width enum, a fixed-length array of a primitive or
record, a nested record, or an explicit `reserved` filler of a byte count. Every
field carries a `little` or `big` endianness marker; the default is little and
the marker is still written, so the bytes are explicit at the table, not
inferred at the review.

The emitter renders one header per record namespace into a committed output
path, containing:

- the packed struct definition, fields in table order, reserved bytes spelled
  out;
- `static_assert` lines for `sizeof` and for every field's `offsetof`, plus a
  `constexpr` layout hash over the ordered field names, widths, offsets and
  endianness, exported as a named constant;
- `constexpr` `encode` and `decode` functions taking a `Span<u8>` (or
  `Span<u8 const>`), each returning `Result<T, SchemaError>`: a decode that
  would read past the span, or an enum value outside its declared range, or a
  `bool` byte that is neither `0` nor `1`, is an error, never a wrapped value;
- compile-time golden vectors: a sample record encoded as a byte table, checked
  by `static_assert`, so the byte image itself is part of the build;
- a generated test TU asserting the golden bytes, the round-trip, and one
  truncation and one domain failure per enum-bearing record.

The C++ follows `docs/cpp.md`: brace initialization, `Result`-based fallibility,
no allocation on the encode/decode path, `narrow`/`narrow_cast` for width
changes. The generated files carry the same provenance banner as bootgen's.
`--check` and the committed-output contract are identical to bootgen's, and a
`schema-check` recipe joins `./dread check` the same way `bootgen-check` did.

## Alternatives considered

1. **Generate at build time from CMake.** Rejected. A build that generates
   source is non-hermetic (the output depends on the generator's version, not
   the checkout) and makes the review surface a diff against a moving target;
   committed output makes every layout change a reviewable diff.
2. **Hand-written structs plus static_asserts.** Rejected, and it is the
   current state. Every record re-implements its encode/decode, the codecs
   drift from the struct, and every review re-derives endianness and padding by
   hand. The static_asserts catch size and offset drift but nothing catches a
   wrong byte order or a missing bounds check.
3. **A generic OCaml runtime schema parser shared with the kernel.** Rejected.
   There is no dune dependency in the kernel by design, and a runtime parser
   adds a moving part to the datapath. The table belongs in the harness; the
   kernel sees only generated C++.
4. **Do nothing.** Rejected as the default but honest: bootgen already covers
   the boot artifacts, and the packed records can stay hand-written until a
   layout bug proves the cost. The proposal is taken up when the first real
   record moves, per the open questions below.

## Risks

- **A generator bug produces a wrong layout.** Mitigation: the generated
  static_asserts pin size and offsets, the golden vectors pin the byte image,
  and both compile-time checks are generated, so a table bug must also fool the
  assertions to ship.
- **Review burden on generated diffs.** Mitigation: deterministic output means
  a diff maps one-to-one to a table change, and the table is the thing
  reviewed; whether the generated C++ is also reviewed is an open question
  below.
- **Drift between table and committed file.** Mitigation: `--check` in the
  commit gate; the drift is named by file, per emitter.
- **Two generators growing divergent conventions.** Mitigation: both share the
  `emitter` shape, the banner and the exit-code contract in `docs/ocaml.md`;
  a third generator is a smell that the shared part should become a module.

## Open questions

Each is the operator's decision; named what it blocks.

1. **Which real records move to the IDL first, and in what order?** Boot
   handoff structures, on-disk structures and MMIO register blocks are the
   candidates. Blocks: whether v1 must support MMIO-sized records or only
   memory-resident ones.
2. **Is the generated C++ reviewed as source, or is the table the only review
   surface?** Blocks: the review convention for `dreados/` or `dreadstd/`
   generated files, and whether the banner may say "review the table".
3. **Where do schema outputs live: `dreados/kernel/gen/` or
   `dreadstd/include/dreadstd/gen/`?** Toolkit-level records (for example a
   wire header dreadstd already owns) arguably belong beside the toolkit.
   Blocks: the emitter table's `relative_path` values, and which include paths
   the generated headers may use.
4. **Is a schema version the layout hash only, or hash plus a monotonic
   number?** Blocks: whether serialized artifacts carry a version field, and
   what a hash change means to a reader of an old artifact.

## Appendix: emitter inventory

Current `Bootgen.emitters`, all committed under `dreados/kernel/gen/`:

| Emitter | Output | Table |
| --- | --- | --- |
| `limine_requests.hpp` | accessors and response declarations for the Limine requests | `requests : request list` |
| `limine_requests.cpp` | validated accessors over the Limine responses | `requests : request list` |
| `linker.ld` | the kernel image layout: sections, entry, base, assertions | `sections : section list`, `entry_symbol`, `image_base`, `assertions` |
| `limine.conf` | the boot configuration rows | `conf_lines : conf_line list` |

The `request` row carries the kernel-side identifier, the request and response
struct types from `<limine.h>`, the request-id macro, the accessor name and
return type, and whether a missing response traps or returns a null equivalent.
Stack size is deliberately not a request. The limine.conf table matches what
`dreados/tools/mkiso.sh` writes apart from the command line, which stays an
mkiso.sh flag. Anything added next follows this row: one table, one emitter,
one committed file, one provenance banner.
