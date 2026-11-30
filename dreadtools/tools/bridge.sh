#!/usr/bin/env bash
# Copy the dune-built OCaml harness to build/<preset>/dread.
#
# build/<preset>/dread is the path every workflow subcommand invokes; dune keeps
# its own copies under dreadtools/_build and never writes into build/.
set -euo pipefail

preset="${1:?usage: bridge.sh <preset>}"
root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
source="$root/dreadtools/_build/default/bin/dread.exe"
target="$root/build/$preset/dread"

if [[ ! -x "$source" ]]; then
    printf 'bridge: %s is missing; run "dune build @all" in dreadtools/\n' "$source" >&2
    exit 1
fi

mkdir -p -- "$root/build/$preset"
# The dune-built executable is 0555, so a second bridge run would otherwise
# fail to open the existing read-only copy. Removing the destination first is
# safe: it is a derived artifact, never a source file.
cp -f -- "$source" "$target"
chmod +x -- "$target"
# The bridge line goes to stderr: the shim's stdout belongs to the invoked
# command (status --markdown and friends are consumed as their stdout).
printf 'bridge: %s\n' "$target" >&2
