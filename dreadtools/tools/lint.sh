#!/usr/bin/env bash
# Syntax-check and shellcheck every shell script under dreadtools/.
#
# The shellcheck binary comes from the pinned devshell; _build/ is dune output
# and is skipped.
set -euo pipefail

root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
cd -- "$root"

command -v shellcheck >/dev/null 2>&1 || {
    printf 'lint: shellcheck is not in PATH (run inside the devshell)\n' >&2
    exit 2
}

tmp=$(mktemp) || {
    printf 'lint: cannot create a temporary file\n' >&2
    exit 2
}
trap 'rm -f "$tmp"' EXIT

if ! error=$(
    find dreadtools -type f -name '*.sh' ! -path '*/_build/*' -print0 2>&1 >"$tmp"
); then
    printf 'lint: cannot scan shell scripts\n%s\n' "$error" >&2
    exit 2
fi
mapfile -d '' files <"$tmp"

if [[ ${#files[@]} -eq 0 ]]; then
    printf 'PASS  lint: no shell scripts\n'
    exit 0
fi

for file in "${files[@]}"; do
    if ! bash -n -- "$file"; then
        printf 'lint: bash -n failed: %s\n' "$file" >&2
        exit 1
    fi
    if ! shellcheck -x -- "$file"; then
        printf 'lint: shellcheck failed: %s\n' "$file" >&2
        exit 1
    fi
done

printf 'PASS  lint: %d script(s)\n' "${#files[@]}"
