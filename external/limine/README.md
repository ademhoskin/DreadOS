# Vendored Limine

Limine is the bootloader for the M0 boot path (docs/design.md S4.1). Everything
here is committed as files. Nothing is downloaded at build time.

| | |
| --- | --- |
| Bootloader release | `v12.11.1` (2026-11-21) |
| Release page | <https://github.com/Limine-Bootloader/Limine/releases/tag/v12.11.1> |
| Binary archive | <https://github.com/Limine-Bootloader/Limine/releases/download/v12.11.1/limine-binary.tar.xz> |
| Binary archive sha256 | `493312624a0a7a3afadcf8e9993f5418a87258d6b54f9d7ebb914037fe089220` |
| Protocol header | `limine-protocol` commit `877c2d4c50e170575f8b8e7fbf7b8fa89b1dc157` |
| Header source | <https://github.com/Limine-Bootloader/limine-protocol/blob/877c2d4c50e170575f8b8e7fbf7b8fa89b1dc157/include/limine.h> |
| License | `LICENSE`, the Limine bootloader BSD-2-Clause license |

`limine.h` carries its own SPDX `0BSD` grant and copyright notice in its header
comment; that notice is retained verbatim in this copy.

## Base revision

docs/design.md S4.1 requires base revision 6 and D5 pins it. `limine.h` does not
encode a supported revision: it defines `LIMINE_BASE_REVISION(N)` as a
parameterised tag (`(N)` is the requested revision) and provides the message
surface for that revision. Support is a bootloader property, verified here from
the pinned release:

- `ChangeLog` for v11.0.0: "Implement support for base revision 6 of the Limine
  boot protocol". v12.11.1 is later than v11.0.0.
- The v12.11.1 release `bootstrap` pins `limine-protocol` at exactly
  `877c2d4c50e170575f8b8e7fbf7b8fa89b1dc157`, so the vendored `limine.h` is the
  header that bootloader was built against.
- The pinned header defines `LIMINE_BASE_REVISION`, the request delimiters, and
  every request struct S4.1 names (`memmap`, `hhdm`, `executable_address`,
  `rsdp`, `mp`, `tsc_frequency`, `paging_mode`,
  `executable_cmdline`, `stack_size`, `firmware_type`).

`limine-bios.sys`, `limine-bios-cd.bin` and `limine-uefi-cd.bin` are taken
byte-for-byte from the release archive. `limine` is the release's own
`limine.c` tool compiled as described below; upstream ships no Linux binary for
it.

## Files

| File | sha256 | Origin |
| --- | --- | --- |
| `LICENSE` | `f174b8ff78f6f8982a1fc992668f8486eb8cf598f6938923c22e9bb50f8338a8` | `limine-binary.tar.xz` |
| `limine` | `a622946df55cdeea02e8299b4919556f6167e23464d2fe713dda4e26082a5435` | built from release `limine.c` |
| `limine-bios-cd.bin` | `b7e71d2162d1656225e39e4cb9e2a13f368a5d3c03c7303b7dae195bfedfafdc` | `limine-binary.tar.xz` |
| `limine-bios.sys` | `dfa6878acf5029509d7ac898667529716684e196d0f6f9d4880bb99cdda6d051` | `limine-binary.tar.xz` |
| `limine.h` | `bd2fa78d45353725952d7f9bd1fec17e3e19e4721af95f961d4d6b9285a1ffeb` | `limine-protocol` at `877c2d4` |
| `limine-uefi-cd.bin` | `e400e9b29aed90131f1bc1f2c4b6d9a8b58426e3318d6cdb7f160094427a2e34` | `limine-binary.tar.xz` |

The `limine` tool is built deterministically from the released `limine.c` with
the pinned devshell's clang 23 (`-g` is deliberately omitted so the debug-info
path does not enter the hash). Boot assets and the protocol header are
byte-identical to their upstream sources; their hashes can be checked against
the release archive and the protocol commit.

## Re-vendor

Run from the monorepo root. The `limine` tool is compiled inside the devshell so
that the recorded hash is reproducible with the pinned clang.

```sh
set -euo pipefail
tag=v12.11.1
protocol=877c2d4c50e170575f8b8e7fbf7b8fa89b1dc157
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

curl -fsSL -o "$tmp/limine-binary.tar.xz" \
    "https://github.com/Limine-Bootloader/Limine/releases/download/$tag/limine-binary.tar.xz"
printf '%s  %s\n' \
    493312624a0a7a3afadcf8e9993f5418a87258d6b54f9d7ebb914037fe089220 \
    "$tmp/limine-binary.tar.xz" | sha256sum -c -
tar -xf "$tmp/limine-binary.tar.xz" -C "$tmp"

mkdir -p external/limine
cp "$tmp/limine-binary/LICENSE" \
   "$tmp/limine-binary/limine-bios.sys" \
   "$tmp/limine-binary/limine-bios-cd.bin" \
   "$tmp/limine-binary/limine-uefi-cd.bin" \
   external/limine/
curl -fsSL -o external/limine/limine.h \
    "https://raw.githubusercontent.com/Limine-Bootloader/limine-protocol/$protocol/include/limine.h"

nix develop --command cc -O2 -pipe -std=c99 -D_FILE_OFFSET_BITS=64 \
    -I "$tmp/limine-binary" "$tmp/limine-binary/limine.c" \
    -o external/limine/limine
chmod +x external/limine/limine

sha256sum external/limine/*
```

`dreados/tools/mkiso.sh` requires `limine`, `limine-bios.sys`,
`limine-bios-cd.bin` and `limine-uefi-cd.bin` in this directory (docs/ci.md S9).
`dreados/CMakeLists.txt` puts this directory on the kernel include path so the
kernel can `#include <limine.h>`.
