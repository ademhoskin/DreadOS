#!/usr/bin/env bash
# Check or apply clang-format to the C/C++ sources in dreados/ and dreadtools/.
#
# Usage: fmt.sh [--check|--write]. The default is --check; --write rewrites the
# targets in place. clang-format comes from the pinned devshell.
set -euo pipefail

root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
cd -- "$root"

mode=--check
if [[ $# -gt 1 ]]; then
    printf 'usage: fmt.sh [--check|--write]\n' >&2
    exit 2
fi
case "${1:-}" in
    ""|--check) mode=--check ;;
    --write) mode=--write ;;
    -h|--help)
        printf 'usage: fmt.sh [--check|--write]\n' >&2
        exit 0
        ;;
    *)
        printf 'usage: fmt.sh [--check|--write]\n' >&2
        exit 2
        ;;
esac

# NUL-separated so paths with spaces survive, and the exclusions apply at any
# depth because build/ and _build/ are both per-directory names.
tmp=$(mktemp) || {
    printf 'fmt: cannot create a temporary file\n' >&2
    exit 2
}
trap 'rm -f "$tmp"' EXIT
if ! error=$(
    find dreados dreadtools -type f \
        \( -name '*.c' -o -name '*.cc' -o -name '*.cpp' -o -name '*.cxx' \
        -o -name '*.h' -o -name '*.hh' -o -name '*.hpp' -o -name '*.hxx' \
        -o -name '*.inl' \) \
        ! -path 'dreadtools/legacy/*' \
        ! -path '*/build/*' \
        ! -path '*/_build/*' \
        -print0 2>&1 >"$tmp"
); then
    printf 'fmt: cannot scan sources\n%s\n' "$error" >&2
    exit 2
fi
mapfile -d '' files < "$tmp"

if [[ ${#files[@]} -eq 0 ]]; then
    printf 'PASS  fmt: no C/C++ sources yet\n'
    exit 0
fi

command -v clang-format >/dev/null 2>&1 || {
    printf 'fmt: clang-format is not in PATH (run inside the devshell)\n' >&2
    exit 2
}

if [[ $mode == --write ]]; then
    if ! output=$(printf '%s\0' "${files[@]}" | xargs -0 -n 64 clang-format -i 2>&1); then
        printf '%s\n' "$output"
        printf 'fmt: clang-format failed\n' >&2
        exit 1
    fi
    printf 'PASS  fmt: formatted %d file(s)\n' "${#files[@]}"
    exit 0
fi

# xargs exits non-zero when any chunk reports a difference; collect the
# formatter's own output so the caller sees the offending file and line.
if ! output="$(
    printf '%s\0' "${files[@]}" \
        | xargs -0 -n 64 clang-format --dry-run --Werror 2>&1
)"; then
    printf '%s\n' "$output"
    printf 'clang-format is not clean:\n'
    printf 'run `just fmt`\n'
    exit 1
fi
printf 'PASS  fmt: clean, %d file(s)\n' "${#files[@]}"
