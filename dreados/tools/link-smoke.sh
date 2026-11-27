#!/usr/bin/env bash
# Link a throwaway object with the kernel linker script and assert the image
# shape the kernel link contract requires. No kernel source is compiled here.
#
# The throwaway object defines _start in .text.start and the Limine request
# marker pair, so the link exercises every placement rule the script has.
set -euo pipefail

usage() {
    cat >&2 <<'EOF'
usage: link-smoke.sh

Builds build/link-smoke/smoke.o and smoke.elf, links them with the kernel flag
set and dreados/kernel/linker.ld, and checks the result with llvm-readelf.
Exits non-zero on any violation.
EOF
}

die() {
    printf 'link-smoke: %s\n' "$*" >&2
    exit 1
}

repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
linker="$repo/dreados/kernel/linker.ld"
outdir="$repo/build/link-smoke"
cxx=${CXX:-clang++}

[[ -f "$linker" ]] || die "missing linker script: $linker"
mkdir -p -- "$outdir"

# llvm-readelf is the checker. Prefer the devshell, but allow the environment
# to name it and fall back to a nix store LLVM when the script is run outside
# `nix develop`.
readelf=${LLVM_READELF:-}
if [[ -z "$readelf" ]]; then
    if command -v llvm-readelf >/dev/null 2>&1; then
        readelf=$(command -v llvm-readelf)
    else
        readelf=$(compgen -G '/nix/store/*-llvm-*/bin/llvm-readelf' | sort -V | tail -n 1 || true)
    fi
fi
[[ -n "$readelf" ]] || die "llvm-readelf not found; run inside nix develop or set LLVM_READELF"
[[ -x "$readelf" ]] || die "llvm-readelf is not executable: $readelf"

# The kernel link contract, kept in step with DREAD_KERNEL_FLAGS in
# dreados/CMakeLists.txt.
kernel_flags=(
    -ffreestanding
    -fno-exceptions
    -fno-rtti
    -fno-threadsafe-statics
    -fno-use-cxa-atexit
    -mno-red-zone
    -mcmodel=kernel
    -mgeneral-regs-only
    -mstack-protector-guard=global
    -fstack-protector-strong
    -ffunction-sections
    -fdata-sections
    -fno-pie
    -masm=intel
)
warnings=(
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wconversion
    -Wsign-conversion
    -Wundef
    -Wformat=2
    -Werror
)

# The exact link options from dreados/CMakeLists.txt.
link_flags=(
    -nostdlib
    -static
    -no-pie
    -Wl,--build-id=none
    -Wl,--gc-sections
    -Wl,-z,max-page-size=0x1000
    -Wl,-T,"$linker"
)

src="$outdir/smoke.cpp"
obj="$outdir/smoke.o"
img="$outdir/smoke.elf"

cat >"$src" <<'EOF'
#include <limine.h>

#include <stdint.h>

extern "C" {

__attribute__((used, retain, section(".limine_requests_start")))
volatile uint64_t requests_start[] = LIMINE_REQUESTS_START_MARKER;

__attribute__((used, retain, section(".limine_requests")))
volatile struct limine_hhdm_request hhdm_request = {
    .id = LIMINE_HHDM_REQUEST_ID,
    .revision = 0,
    .response = nullptr,
};

__attribute__((used, retain, section(".limine_requests_end")))
volatile uint64_t requests_end[] = LIMINE_REQUESTS_END_MARKER;

__attribute__((used, retain)) const char rodata_probe[] = "dread: link smoke";
__attribute__((used, retain)) int data_probe = 1;
__attribute__((used, retain)) int bss_probe;

__attribute__((section(".text.start"), noreturn)) void _start()
{
    for (;;)
    {
        __asm__ volatile("hlt");
    }
}

}  // extern "C"
EOF

"$cxx" -std=c++23 "${warnings[@]}" "${kernel_flags[@]}" \
    -I "$repo/external/limine" -c "$src" -o "$obj"
"$cxx" "${link_flags[@]}" -o "$img" "$obj"

# -- helpers ------------------------------------------------------------------

section_line() {
    "$readelf" --section-headers --wide "$img" | awk -v n="$1" '
        /^ *\[ *[0-9]+\]/ {
            sub(/^ *\[ *[0-9]+\] +/, "")
            if ($1 == n) { print }
        }'
}

section_field() {
    section_line "$1" | awk -v f="$2" '{ print $f }'
}

fail() {
    printf 'link-smoke: FAIL %s\n' "$*" >&2
    exit 1
}

pass() {
    printf 'link-smoke: ok   %s\n' "$*"
}

# -- entry point and image base ----------------------------------------------

entry=$("$readelf" --file-header "$img" |
    awk '/Entry point address:/ { print $NF }')
text_addr=$(section_field .text 3)
[[ "${entry#0x}" == "${text_addr#0x}" ]] ||
    fail "entry $entry is not the base of .text ($text_addr)"
pass "entry point $entry is the base of .text/.text.start"

base=$("$readelf" --program-headers --wide "$img" |
    awk '$1 == "LOAD" { print $3; exit }')
[[ "${base#0x}" == "ffffffff80000000" ]] ||
    fail "first PT_LOAD vaddr is $base, expected 0xffffffff80000000"
pass "image base is $base"

# -- Limine request section ---------------------------------------------------

req_flags=$(section_field .limine_requests 7)
[[ -n "$req_flags" ]] || fail ".limine_requests section is missing"
[[ "$req_flags" == *W* ]] || fail ".limine_requests is not writable ($req_flags)"
[[ "$req_flags" != *X* ]] || fail ".limine_requests is executable ($req_flags)"
pass ".limine_requests is writable and non-executable ($req_flags)"

for name in .limine_requests_start .limine_requests_end; do
    [[ -n "$(section_line "$name")" ]] || fail "$name section is missing"
done
pass "Limine start and end markers are placed"

# -- no constructors ----------------------------------------------------------

"$readelf" --section-headers --wide "$img" |
    awk '{ sub(/^ *\[ *[0-9]+\] +/, ""); print $1 }' |
    grep -Eq '^\.(init_array|ctors|dtors)$' &&
    fail "a constructor section survived the link"
pass "no .init_array, .ctors or .dtors survived"

# -- .bss is NOBITS -----------------------------------------------------------

bss_type=$(section_field .bss 2)
[[ "$bss_type" == "NOBITS" ]] || fail ".bss is $bss_type, expected NOBITS"
pass ".bss is NOBITS"

# -- PT_LOAD permission set ---------------------------------------------------

mapfile -t loads < <("$readelf" --program-headers --wide "$img" |
    awk '$1 == "LOAD" {
        flags = ""
        for (i = 7; i < NF; i++) flags = flags $i
        gsub(/[^RWXE]/, "", flags)
        printf "%s|%s\n", $3, flags
    }')
[[ ${#loads[@]} -eq 3 ]] ||
    fail "expected 3 PT_LOAD segments, found ${#loads[@]}"

IFS='|' read -r _ text_flags <<<"${loads[0]}"
IFS='|' read -r _ rodata_flags <<<"${loads[1]}"
IFS='|' read -r _ data_flags <<<"${loads[2]}"

[[ "$text_flags" == *R* && "$text_flags" == *E* && "$text_flags" != *W* ]] ||
    fail "first PT_LOAD is not R+X ($text_flags)"
[[ "$rodata_flags" == *R* && "$rodata_flags" != *W* && "$rodata_flags" != *E* ]] ||
    fail "second PT_LOAD is not R ($rodata_flags)"
[[ "$data_flags" == *R* && "$data_flags" == *W* && "$data_flags" != *E* ]] ||
    fail "third PT_LOAD is not RW ($data_flags)"
pass "PT_LOAD permissions are RX/R/RW (text=$text_flags rodata=$rodata_flags data=$data_flags)"

printf 'link-smoke: %s is well formed\n' "$img"
