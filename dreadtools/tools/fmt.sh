#!/usr/bin/env bash
# Check or apply clang-format, shfmt, nixfmt and `just --fmt` to this repo.
#
# Usage: fmt.sh [--check|--write]. The default is --check; --write rewrites the
# targets in place. The formatters come from the pinned devshell.
set -euo pipefail

root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
cd -- "$root"

mode=--check
if [[ $# -gt 1 ]]; then
    printf 'usage: fmt.sh [--check|--write]\n' >&2
    exit 2
fi
case "${1:-}" in
    "" | --check) mode=--check ;;
    --write) mode=--write ;;
    -h | --help)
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

need() {
    command -v "$1" >/dev/null 2>&1 || {
        printf 'fmt: %s is not in PATH (run inside the devshell)\n' "$1" >&2
        exit 2
    }
}

# scan <find arguments...>: fills `files` with the matching NUL-separated paths.
scan() {
    if ! error=$(find "$@" -print0 2>&1 >"$tmp"); then
        printf 'fmt: cannot scan sources\n%s\n' "$error" >&2
        exit 2
    fi
    mapfile -d '' files <"$tmp"
}

failed=0

scan dreados dreadtools -type f \
    \( -name '*.c' -o -name '*.cc' -o -name '*.cpp' -o -name '*.cxx' \
    -o -name '*.h' -o -name '*.hh' -o -name '*.hpp' -o -name '*.hxx' \
    -o -name '*.inl' \) \
    ! -path '*/build/*' \
    ! -path '*/_build/*'
if [[ ${#files[@]} -eq 0 ]]; then
    printf 'PASS  fmt: no C/C++ sources yet\n'
elif [[ $mode == --write ]]; then
    need clang-format
    if ! output=$(printf '%s\0' "${files[@]}" | xargs -0 -n 64 clang-format -i 2>&1); then
        printf '%s\n' "$output"
        printf 'fmt: clang-format failed\n' >&2
        exit 1
    fi
    printf 'PASS  fmt: formatted %d C/C++ file(s)\n' "${#files[@]}"
else
    need clang-format
    # xargs exits non-zero when any chunk reports a difference; collect the
    # formatter's own output so the caller sees the offending file and line.
    if ! output="$(
        printf '%s\0' "${files[@]}" |
            xargs -0 -n 64 clang-format --dry-run --Werror 2>&1
    )"; then
        printf '%s\n' "$output"
        printf 'clang-format is not clean:\n'
        printf "run \`just fmt\`\n"
        failed=1
    else
        printf 'PASS  fmt: clean, %d C/C++ file(s)\n' "${#files[@]}"
    fi
fi

scan dreados dreadtools -type f -name '*.sh' \
    ! -path '*/build/*' \
    ! -path '*/_build/*'
if [[ ${#files[@]} -eq 0 ]]; then
    printf 'PASS  fmt: no shell scripts\n'
elif [[ $mode == --write ]]; then
    need shfmt
    if ! output=$(shfmt -w -i 4 -ci -- "${files[@]}" 2>&1); then
        printf '%s\n' "$output"
        printf 'fmt: shfmt failed\n' >&2
        exit 1
    fi
    printf 'PASS  fmt: formatted %d shell script(s)\n' "${#files[@]}"
else
    need shfmt
    if ! output=$(shfmt -d -i 4 -ci -- "${files[@]}" 2>&1); then
        printf '%s\n' "$output"
        printf 'shfmt is not clean:\n'
        printf "run \`just fmt\`\n"
        failed=1
    else
        printf 'PASS  fmt: clean, %d shell script(s)\n' "${#files[@]}"
    fi
fi

nix_files=(flake.nix)
while IFS= read -r -d '' file; do
    nix_files+=("$file")
done < <(find nix -type f -name '*.nix' -print0 2>/dev/null)

if [[ $mode == --write ]]; then
    need nixfmt
    if ! output=$(nixfmt "${nix_files[@]}" 2>&1); then
        printf '%s\n' "$output"
        printf 'fmt: nixfmt failed\n' >&2
        exit 1
    fi
    printf 'PASS  fmt: formatted %d Nix file(s)\n' "${#nix_files[@]}"
else
    need nixfmt
    if ! output=$(nixfmt --check "${nix_files[@]}" 2>&1); then
        printf '%s\n' "$output"
        printf 'nixfmt is not clean:\n'
        printf "run \`just fmt\`\n"
        failed=1
    else
        printf 'PASS  fmt: clean, %d Nix file(s)\n' "${#nix_files[@]}"
    fi
fi

if [[ $mode == --write ]]; then
    need just
    if ! output=$(just --fmt 2>&1); then
        printf '%s\n' "$output"
        printf 'fmt: just --fmt failed\n' >&2
        exit 1
    fi
    printf 'PASS  fmt: formatted justfile\n'
else
    need just
    if ! output=$(just --fmt --check 2>&1); then
        printf '%s\n' "$output"
        printf 'justfile is not clean:\n'
        printf "run \`just fmt\`\n"
        failed=1
    else
        printf 'PASS  fmt: clean, justfile\n'
    fi
fi

exit "$failed"
