#!/usr/bin/env bash
# Boot the {preset} x {variant} matrix and assert each boot's markers.
#
# The OCaml harness used to do this; the loop is now a ./dread subcommand plus this
# script so the harness keeps only the QEMU-decoding logic that needs it.
set -euo pipefail

usage() {
    cat >&2 <<'EOF'
usage: boot-matrix.sh [--plan]

  --plan   print one "<preset> <variant> <iso>" line per case and exit

Environment:
  DREAD                  harness binary (default build/debug/dread)
  DREAD_MATRIX_PRESETS   presets (default "debug release")
  DREAD_MATRIX_VARIANTS  variants (default "smoke"; full target set "smoke faults sched pci net")
  DREAD_MATRIX_TIMEOUT   seconds per boot (default 180)
EOF
}

die() {
    printf 'boot-matrix: %s\n' "$*" >&2
    exit 78
}

fail() {
    printf 'boot-matrix: %s\n' "$*" >&2
    exit 1
}

repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
cd -- "$repo"

plan=0
case "${1-}" in
    "") ;;
    --plan) plan=1 ;;
    -h | --help)
        usage
        exit 0
        ;;
    *)
        usage
        exit 2
        ;;
esac
[[ $# -le 1 ]] || {
    usage
    exit 2
}

read -r -a presets <<<"${DREAD_MATRIX_PRESETS:-debug release}"
# A milestone adds its variant here and to its gate in the same change. The full
# target set is spelled out explicitly:
# DREAD_MATRIX_VARIANTS="smoke faults sched pci net"
read -r -a variants <<<"${DREAD_MATRIX_VARIANTS:-smoke}"
timeout=${DREAD_MATRIX_TIMEOUT:-180}
dread=${DREAD:-build/debug/dread}

name_pattern='^[a-z][a-z0-9-]*$'
for preset in "${presets[@]}"; do
    [[ $preset =~ $name_pattern ]] || {
        printf "bad preset '%s'\n" "$preset" >&2
        exit 2
    }
done
for variant in "${variants[@]}"; do
    [[ $variant =~ $name_pattern ]] || {
        printf "bad variant '%s'\n" "$variant" >&2
        exit 2
    }
done

if [[ $plan -eq 1 ]]; then
    for preset in "${presets[@]}"; do
        for variant in "${variants[@]}"; do
            printf '%-8s %-7s %s\n' "$preset" "$variant" \
                "$repo/build/iso/$preset-$variant.iso"
        done
    done
    exit 0
fi

[[ -x $dread ]] || die "$dread is not executable (run \`./dread build\`)"
mkdir -p build/iso

for preset in "${presets[@]}"; do
    cmake --preset "$preset"
    cmake --build --preset "$preset" --target vmlinux
    [[ -f build/$preset/vmlinux ]] || fail "preset $preset produced no build/$preset/vmlinux"
done

boots=0
for preset in "${presets[@]}"; do
    for variant in "${variants[@]}"; do
        iso=build/iso/$preset-$variant.iso
        bash dreados/tools/mkiso.sh --kernel "build/$preset/vmlinux" \
            --out "$iso" --cmdline "test=$variant quiet=0"
        "$dread" qemu --iso "$repo/$iso" \
            --expect 'dread: boot ok' --expect 'dread: memmap ok' \
            --expect 'dread: mm init ok' \
            --expect "dread: test $variant ok" \
            --exit-code 0 --serial "build/serial-$preset-$variant.log" \
            --timeout "$timeout"
        boots=$((boots + 1))
    done
done

printf 'PASS  qemu matrix: %d boot(s)\n' "$boots"
