#!/usr/bin/env bash
# Prove the linked kernel image has no host-runtime baggage.
#
# Usage: artifacts.sh <vmlinux>. Requires an empty `nm -u`, no `.init_array` or
# `.ctors` section, and a non-zero ELF entry point. DREAD_NM and DREAD_READELF
# override the tools (defaults: llvm-nm and llvm-readelf from the devshell).
set -euo pipefail

root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
cd -- "$root"

die() {
    printf 'artifacts: %s\n' "$*" >&2
    exit 78
}

if [[ $# -ne 1 ]]; then
    printf 'usage: artifacts.sh <vmlinux>\n' >&2
    exit 2
fi
image=$1
[[ -f $image ]] || die "vmlinux not found: $image"

nm=${DREAD_NM:-llvm-nm}
readelf=${DREAD_READELF:-llvm-readelf}
problems=()

if ! undefined=$("$nm" -u "$image" 2>&1); then
    printf 'artifacts: %s -u failed:\n%s\n' "$nm" "$undefined" >&2
    exit 2
fi
if [[ -n ${undefined//[[:space:]]/} ]]; then
    problems+=("nm -u is not empty:"$'\n'"$undefined")
fi

if ! sections=$("$readelf" -S --wide "$image" 2>&1); then
    printf 'artifacts: %s -S failed:\n%s\n' "$readelf" "$sections" >&2
    exit 2
fi
if [[ $sections == *".init_array"* ]]; then
    problems+=("the image has a .init_array section (a global constructor ran)")
fi
if [[ $sections == *".ctors"* ]]; then
    problems+=("the image has a .ctors section (a global constructor ran)")
fi

if ! header=$("$readelf" -h "$image" 2>&1); then
    printf 'artifacts: %s -h failed:\n%s\n' "$readelf" "$header" >&2
    exit 2
fi
entry=""
if [[ $header =~ Entry\ point\ address:[[:space:]]+(0[xX])?([0-9a-fA-F]+) ]]; then
    entry=${BASH_REMATCH[2],,}
    # Drop leading zeros so the printed value is the number, not the field's
    # fixed width. A non-zero digit anywhere keeps the value meaningful.
    while [[ $entry == 0* && ${#entry} -gt 1 ]]; do
        entry=${entry:1}
    done
fi
if [[ -z $entry || $entry == 0 ]]; then
    problems+=("the ELF entry point is zero (no _start)")
fi

if [[ ${#problems[@]} -ne 0 ]]; then
    printf 'artifact gate failed:\n' >&2
    for problem in "${problems[@]}"; do
        printf '  - %s\n' "$problem" >&2
    done
    exit 1
fi

printf 'PASS  artifacts: nm -u empty, no ctors, entry 0x%s\n' "$entry"
