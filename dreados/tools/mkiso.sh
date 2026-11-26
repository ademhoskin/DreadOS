#!/usr/bin/env bash
# Build a bootable Limine hybrid ISO around a built vmlinux.
#
# The kernel command line is baked in because Limine passes its own config's
# CMDLINE to the kernel: the boot matrix rebuilds the ISO per variant rather
# than teaching the kernel to re-read QEMU's argv.
set -euo pipefail

usage() {
    cat >&2 <<'EOF'
usage: mkiso.sh --kernel <vmlinux> --out <image.iso> [--cmdline "test=smoke quiet=0"]

Requires external/limine/{limine,limine-bios.sys,limine-bios-cd.bin,limine-uefi-cd.bin}
and xorriso. See docs/ci.md for the pinned vendor step.
EOF
}

die() {
    printf 'mkiso: %s\n' "$*" >&2
    exit 78
}

# The monorepo root: limine is vendored once for the whole tree and build/ is the
# superbuild's binary directory.
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
limine="$repo/external/limine"
kernel=""
out=""
cmdline="test=smoke quiet=0"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --kernel)
            [[ $# -ge 2 ]] || die "--kernel needs a value"
            kernel=$2
            shift 2
            ;;
        --out)
            [[ $# -ge 2 ]] || die "--out needs a value"
            out=$2
            shift 2
            ;;
        --cmdline)
            [[ $# -ge 2 ]] || die "--cmdline needs a value"
            cmdline=$2
            shift 2
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            usage
            die "unknown argument: $1"
            ;;
    esac
done

[[ -n "$kernel" ]] || die "--kernel is required"
[[ -f "$kernel" ]] || die "kernel not found: $kernel (build it first)"
[[ -n "$out" ]] || die "--out is required"

for asset in limine limine-bios.sys limine-bios-cd.bin limine-uefi-cd.bin; do
    [[ -f "$limine/$asset" ]] || die "missing external/limine/$asset; vendor the pinned limine release (see docs/ci.md)"
done
[[ -x "$limine/limine" ]] || die "external/limine/limine is not executable"
command -v xorriso >/dev/null 2>&1 || die "xorriso is not in PATH (run inside the devshell)"

mkdir -p -- "$repo/build"
iso_root=$(mktemp -d "$repo/build/iso-root.XXXXXX")
trap 'rm -rf -- "$iso_root"' EXIT

mkdir -p -- "$iso_root/boot" "$iso_root/limine"
cp -- "$kernel" "$iso_root/boot/vmlinux"
cp -- "$limine/limine-bios.sys" "$limine/limine-bios-cd.bin" "$limine/limine-uefi-cd.bin" "$iso_root/limine/"

# Limine v12 config syntax: options are `key: value`, menu entries begin with
# `/`. The older `KEY=value` / `: Name` form is not parsed by v12 and yields
# "config file contains no valid entries", which hangs the boot at the menu.
cat > "$iso_root/limine.conf" <<EOF
timeout: 0
/DreadheadOS
    protocol: limine
    kernel_path: boot():/boot/vmlinux
    cmdline: $cmdline
EOF

mkdir -p -- "$(dirname -- "$out")"
xorriso -as mkisofs \
    -b limine/limine-bios-cd.bin \
    -no-emul-boot -boot-load-size 4 -boot-info-table \
    --efi-boot limine/limine-uefi-cd.bin \
    -efi-boot-part --efi-boot-image \
    --protective-msdos-label \
    "$iso_root" -o "$out" >/dev/null
"$limine/limine" bios-install "$out" >/dev/null

printf 'dread: iso %s (cmdline: %s)\n' "$out" "$cmdline" >&2
