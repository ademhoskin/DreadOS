#!/usr/bin/env bash
# Mutation-test the host tier. `dread mutate [config]` runs mull.yaml (the
# demonstration scope), `dread mutate-full` runs mull-full.yaml.
#
# The mutation devshell pins clang 22 because mull's compiler plugin is
# version-locked to LLVM 22 on Linux; the default shell stays on 23. The build
# is clean-first because the plugin embeds only the mutants its config selects:
# a cached binary built for mull.yaml would under-report for mull-full.yaml,
# and vice versa.
set -euo pipefail

config="${1:?usage: mutate.sh <config>}"
root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd -- "$root"
export MULL_CONFIG="$PWD/$config"
# The embedded script must not expand $PWD's variables in this shell.
# shellcheck disable=SC2016
nix develop .#mutation -c bash -c '
    set -euo pipefail
    cmake --preset mutation
    cmake --build --preset mutation --clean-first
    (
        cd dreadstd
        cmake --preset mutation
        cmake --build --preset mutation --clean-first
    )
    binaries=()
    while IFS= read -r -d "" b; do binaries+=("$b"); done < <(
        find build/mutation -type f -executable -name "test_*" -print0 2>/dev/null
    )
    if [[ -x dreadstd/build-mutation/tests ]]; then
        binaries+=(dreadstd/build-mutation/tests)
    fi
    if [[ ${#binaries[@]} -eq 0 ]]; then
        echo "dread: mutation: no test binaries found" >&2
        exit 1
    fi
    mkdir -p build/mutation/mull-report
    status=0
    for b in "${binaries[@]}"; do
        name=$(basename "$b")
        echo "dread: mutation: $b"
        mull-runner --ide-reporter-show-killed --timeout 30000 \
            --reporters Elements \
            --report-dir build/mutation/mull-report --report-name "$name" "$b" || status=$?
    done
    exit "$status"
'
