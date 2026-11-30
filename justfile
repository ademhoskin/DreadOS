# DreadheadOS monorepo: root task runner.
#
# CMake owns the kernel build; dune owns the harness. The harness is the OCaml
# binary build/<preset>/dread (dreadtools/): every tier records its state through
# `dread gates run`, and `dread gates status` is the only place a tier's claim
# lives. Build output, gate state and benchmark rows all land under build/.
set shell := ["bash", "-euo", "pipefail", "-c"]

default: check

# ---- the gate table ---------------------------------------------------------

# Print what each tier claims and whether it can prove it yet.
status *args: build-debug
    build/debug/dread gates status {{ args }}

# The gate table as Markdown, for a CI job summary.
status-md: build-debug
    build/debug/dread gates status --markdown

# Everything a commit must pass. SKIP is allowed while the tree is pre-alpha.
check: fmt-check style tidy budgets test-harness test-host test-kernel lint-dreadtools lint-workflows bootgen-check

# The gate for tiers whose kernel variants exist; each milestone moves its gate here as it lands.
check-full: check test-qemu test-shape test-uapi

# The release gate: every tier must have proved its claim, not skipped it.
check-strict: check-full
    build/debug/dread gates status --strict

# ---- control plane ----------------------------------------------------------

fmt:
    cd dreadtools && dune fmt
    bash dreadtools/tools/fmt.sh --write

fmt-check:
    bash dreadtools/tools/fmt.sh --check
    cd dreadtools && dune build @fmt

lint-dreadtools:
    cd dreadtools && dune build @all @fmt
    bash dreadtools/tools/lint.sh

# Lint .forgejo/workflows: every job needs `runs-on:`, `timeout-minutes:` and
# `run:` steps that only call existing recipes.
lint-workflows: build-debug
    build/debug/dread workflows

tidy: build-debug
    build/debug/dread tidy --compile-commands build/debug/compile_commands.json --compile-commands build/host/compile_commands.json

style: build-debug
    build/debug/dread style

budgets: build-debug
    build/debug/dread gates run budgets -- build/debug/dread budgets --check

bootgen-check: build-debug
    build/debug/dread bootgen --check

test-harness: build-debug
    build/debug/dread gates run harness -- bash -c 'cd dreadtools && dune build --no-buffer --force @runtest && ../build/debug/dread selftest'

test-host: build-debug configure-host
    build/debug/dread gates run host -- bash -c 'cmake --build --preset host && ctest --preset host --output-on-failure'

test-link:
    bash dreados/tools/link-smoke.sh

test-kernel: build-debug
    just test-link
    build/debug/dread gates run kernel -- bash -c 'cmake --build --preset debug --target vmlinux && bash dreados/tools/artifacts.sh build/debug/vmlinux'

# ---- QEMU tiers -------------------------------------------------------------

# M0 boot proof: one QEMU boot of the smoke image, markers in order, exit 0.
test-boot: build-debug iso
    build/debug/dread gates run qemu -- build/debug/dread qemu --iso build/dread.iso --expect 'dread: boot ok' --expect 'dread: test smoke ok' --exit-code 0

test-qemu: build-debug configure-release
    build/debug/dread gates run qemu -- bash dreadtools/tools/boot-matrix.sh

test-shape: build-debug configure-shape
    build/debug/dread gates run shape -- build/debug/dread bench --gate shape

# The showcase: a ring-3 process forwards userspace -> NIC with no syscall.
test-uapi: build-debug configure-shape
    build/debug/dread gates run uapi -- build/debug/dread bench --gate uapi

# ---- nightly, advisory ------------------------------------------------------

bench-latency: build-debug configure-release
    build/debug/dread gates run kvm -- build/debug/dread bench --gate latency

bench-uapi: build-debug configure-release
    build/debug/dread gates run kvm -- build/debug/dread bench --gate uapi-bench

# ---- mutation (advisory for now) -------------------------------------------

# Mutation-test the host tier on the demonstration scope: one function in
# dreadstd/mm/arena.hpp, per mull-demo.ranges. Exits nonzero on surviving
# mutants, so a passing run means the suite killed every mutant in range.
mutate:
    @just _mutate mull.yaml

# Full-repo mutation: the nightly lane. Same filters, no line restriction.
mutate-full:
    @just _mutate mull-full.yaml

# Shared body. The mutation devshell pins clang 22 because mull's compiler
# plugin is version-locked to LLVM 22 on Linux; the default shell stays on 23.
# The build is clean-first because the plugin embeds only the mutants its config
# selects: a cached binary built for mull.yaml would under-report for
# mull-full.yaml, and vice versa.
_mutate config:
    #!/usr/bin/env bash
    set -euo pipefail
    export MULL_CONFIG="$PWD/{{ config }}"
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

# The vendored library owns its own gate; the monorepo does not reproduce it.
check-dreadstd: build-debug
    build/debug/dread gates run dreadstd -- bash -c 'cd dreadstd && just check'

# ---- image ------------------------------------------------------------------

iso: configure-release
    cmake --build --preset release --target vmlinux
    bash dreados/tools/mkiso.sh --kernel build/release/vmlinux --out build/dread.iso

run: build-debug iso
    build/debug/dread qemu --iso build/dread.iso --interactive

# ---- configure and build ----------------------------------------------------

configure-debug:
    @cmake --preset debug

configure-release:
    @cmake --preset release

configure-shape:
    @cmake --preset shape

configure-host:
    @cmake --preset host

# The harness binary every recipe above invokes. dune builds it under
# dreadtools/_build; bridge.sh copies it to build/debug/dread.
build-debug: configure-debug
    cd dreadtools && dune build @all
    bash dreadtools/tools/bridge.sh debug

clean:
    rm -rf build
