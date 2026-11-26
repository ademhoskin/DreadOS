#!/usr/bin/env bash
# Reproduce the OCaml-port findings found in review: signal decoding, symlink
# following, unreadable directories, stdout/stderr ordering (redirected and on
# a pty) and the unreadable/missing root message.
#
# Each case runs the C++ reference and the OCaml binary side by side in its own
# throwaway DREAD_ROOT, so the shared build/gates state files are never touched.
#
#   DREAD_CPP=path/to/build/debug/dread \
#   DREAD_OCAML=path/to/dreadtools/_build/default/bin/dread.exe \
#   dreadtools/tests/repro/run.sh
#
# Exit status is 0 only when every comparison matches and every OCaml case
# reports the expected result.

set -u

here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../../.." && pwd)
cpp=${DREAD_CPP:-"$repo/build/debug/dread"}
ocaml=${DREAD_OCAML:-"$repo/dreadtools/_build/default/bin/dread.exe"}

failures=0
tmp=

cleanup() {
    if [ -n "$tmp" ]; then
        chmod -R u+rwX "$tmp" 2>/dev/null || true
        rm -rf "$tmp"
    fi
}
trap cleanup EXIT

report() {
    local case=$1
    shift
    printf '%-4s %s\n' "$case" "$*"
}

failed() {
    local case=$1
    shift
    failures=$((failures + 1))
    printf 'FAIL %s %s\n' "$case" "$*" >&2
}

# make_root <name>: a minimal repository root under $tmp.
make_root() {
    local root="$tmp/$1"
    mkdir -p "$root/dreados/tests/budgets" "$root/build/gates"
    printf 'a = 1\n' >"$root/dreados/tests/budgets/one.txt"
    printf 'x = 0\n' >"$root/justfile"
    : >"$root/CMakeLists.txt"
    printf '%s\n' "$root"
}

# run_in <root> <binary> <output-prefix> <args...>: run with only PATH and
# DREAD_ROOT from the environment, keeping both streams and the exit code.
run_in() {
    local root=$1
    local bin=$2
    local prefix=$3
    shift 3
    env -i PATH="$PATH" DREAD_ROOT="$root" "$bin" "$@" \
        >"$prefix.out" 2>"$prefix.err"
    printf '%s\n' "$?" >"$prefix.exit"
}

# same <case> <file>: compare the two captured files byte for byte.
same() {
    local case=$1
    local file=$2
    if ! cmp -s "$tmp/cpp.$file" "$tmp/ocaml.$file"; then
        failed "$case" "$file differs"
        diff -u "$tmp/cpp.$file" "$tmp/ocaml.$file" >&2 || true
    fi
}

# same_after_timing <case> <file>: compare after eliding the recorded seconds.
same_after_timing() {
    local case=$1
    local file=$2
    sed -E 's/\([0-9]+\.[0-9]+s\)/(Xs)/g' "$tmp/cpp.$file" >"$tmp/cpp.$file.norm"
    sed -E 's/\([0-9]+\.[0-9]+s\)/(Xs)/g' "$tmp/ocaml.$file" >"$tmp/ocaml.$file.norm"
    if ! cmp -s "$tmp/cpp.$file.norm" "$tmp/ocaml.$file.norm"; then
        failed "$case" "$file differs after timing"
        diff -u "$tmp/cpp.$file.norm" "$tmp/ocaml.$file.norm" >&2 || true
    fi
}

expect_exit() {
    local case=$1
    local prefix=$2
    local want=$3
    local got
    got=$(cat "$prefix.exit")
    if [ "$got" != "$want" ]; then
        failed "$case" "exit $got, expected $want"
    fi
}

# run_merged <root> <binary> <output-prefix> <args...>: run with stdout and
# stderr sharing one redirected file, as `2>&1` does, keeping the exit code.
run_merged() {
    local root=$1
    local bin=$2
    local prefix=$3
    shift 3
    env -i PATH="$PATH" DREAD_ROOT="$root" "$bin" "$@" \
        >"$prefix.merged" 2>&1
    printf '%s\n' "$?" >"$prefix.exit"
}

# run_pty <root> <binary> <output-prefix> <args...>: run with stdout and stderr
# sharing a pseudo-terminal, where the C++ stdout is line-buffered. The pty
# merges the streams, so the comparison is on the combined bytes and the exit
# status. `script -e` propagates the child's exit code.
run_pty() {
    local root=$1
    local bin=$2
    local prefix=$3
    shift 3
    local command
    command=$(printf '%q ' env -i PATH="$PATH" DREAD_ROOT="$root" "$bin" "$@")
    script -qec "$command" /dev/null >"$prefix.pty"
    printf '%s\n' "$?" >"$prefix.exit"
}

# strip_timing <file>: normalise the recorded seconds so two runs compare.
strip_timing() {
    sed -E 's/\([0-9]+\.[0-9]+s\)/(Xs)/g' "$1"
}

# A. Signal status: gates run budgets with a child killed by each signal. The
# recorded detail must use the POSIX status (128 + number) in both binaries.
case_a() {
    for pair in TERM:143 KILL:137 INT:130 HUP:129; do
        signal=${pair%%:*}
        want=${pair##*:}
        for side in cpp ocaml; do
            root=$(make_root "a-$signal-$side")
            if [ "$side" = cpp ]; then bin=$cpp; else bin=$ocaml; fi
            run_in "$root" "$bin" "$tmp/$side.a" \
                gates run budgets -- sh -c "kill -$signal \$\$"
            detail=$(sed -n 's/^detail=//p' "$root/build/gates/budgets.status")
            printf '%s\n' "$detail" >"$tmp/$side.a.detail"
            expect_exit "A/$signal/$side" "$tmp/$side.a" 1
            if [ "$detail" != "exit status $want" ]; then
                failed "A/$signal/$side" "detail '$detail', expected 'exit status $want'"
            fi
        done
        same "A/$signal" a.detail
        same_after_timing "A/$signal" a.out
        same_after_timing "A/$signal" a.err
        same "A/$signal" a.exit
    done
    report A 'TERM/KILL/INT/HUP all record 143/137/130/129 and exit 1'
}

# B. Symlink following: a directory symlink back to its own directory must not
# be entered, while a symlink to a regular file is indexed, as lstat and
# recursive_directory_iterator do.
case_b() {
    for side in cpp ocaml; do
        root=$(make_root "b-$side")
        budgets="$root/dreados/tests/budgets"
        printf 'b = 2\n' >"$budgets/two.txt"
        ln -s . "$budgets/self"
        ln -s one.txt "$budgets/alias.txt"
        if [ "$side" = cpp ]; then bin=$cpp; else bin=$ocaml; fi
        run_in "$root" "$bin" "$tmp/$side.b-budgets" budgets
        run_in "$root" "$bin" "$tmp/$side.b-status" gates status
        expect_exit "B/$side/budgets" "$tmp/$side.b-budgets" 0
        expect_exit "B/$side/status" "$tmp/$side.b-status" 0
        # One file is one.txt, two.txt and alias.txt -- never the recursion.
        if [ "$(grep -c 'one.txt\|\balias.txt\b\|\btwo.txt\b' "$tmp/$side.b-budgets.out")" -ne 3 ]; then
            failed "B/$side" 'budget index did not see exactly three files'
        fi
    done
    same B b-budgets.out
    same B b-budgets.err
    same B b-budgets.exit
    same B b-status.out
    same B b-status.err
    same B b-status.exit
    report B 'directory symlink ignored, file symlink indexed, identical status/budgets'
}

# C. Unreadable directories: a chmod 000 nested directory is skipped. The
# readable budget file is created first so the C++ recursive iterator has
# already seen it when the unreadable entry fails.
case_c() {
    for side in cpp ocaml; do
        root=$(make_root "c-$side")
        budgets="$root/dreados/tests/budgets"
        mkdir "$budgets/zzz-unreadable"
        printf 'hidden = 1\n' >"$budgets/zzz-unreadable/x.txt"
        chmod 000 "$budgets/zzz-unreadable"
        if [ "$side" = cpp ]; then bin=$cpp; else bin=$ocaml; fi
        run_in "$root" "$bin" "$tmp/$side.c-status" gates status
        run_in "$root" "$bin" "$tmp/$side.c-budgets" budgets
        expect_exit "C/$side/status" "$tmp/$side.c-status" 0
        expect_exit "C/$side/budgets" "$tmp/$side.c-budgets" 0
        chmod 700 "$budgets/zzz-unreadable"
    done
    same C c-status.out
    same C c-status.err
    same C c-status.exit
    same C c-budgets.out
    same C c-budgets.err
    same C c-budgets.exit
    report C 'unreadable nested directory skipped, both exit 0'
}

# D. Stream ordering. The C++ keeps stdout block-buffered when redirected and
# line-buffered on a terminal, and stderr is unbuffered either way. The OCaml
# binary must reproduce both: the child's output precedes RUN in a redirected
# file, RUN precedes the child on a pty, and FAIL reaches the file before the
# buffered RUN line on the failure path.
case_d() {
    local root bin order first want kind child want_exit

    # D/success: separate streams, redirected.
    for side in cpp ocaml; do
        root=$(make_root "d-success-$side")
        if [ "$side" = cpp ]; then bin=$cpp; else bin=$ocaml; fi
        run_in "$root" "$bin" "$tmp/$side.d-success" gates run budgets -- \
            sh -c 'echo CHILD-OUT'
        expect_exit "D/success/$side" "$tmp/$side.d-success" 0
        if [ "$(head -1 "$tmp/$side.d-success.out")" != CHILD-OUT ]; then
            failed "D/success/$side" 'child output is not the first stdout line'
        fi
    done
    same_after_timing D/success d-success.out
    same D/success d-success.err
    same D/success d-success.exit

    # D/failure: the child writes both streams and exits 3, redirected into
    # one file. FAIL is unbuffered, so it lands before the buffered RUN.
    for side in cpp ocaml; do
        root=$(make_root "d-failure-$side")
        if [ "$side" = cpp ]; then bin=$cpp; else bin=$ocaml; fi
        run_merged "$root" "$bin" "$tmp/$side.d-failure" gates run budgets -- \
            sh -c 'echo OUT; echo ERR >&2; exit 3'
        expect_exit "D/failure/$side" "$tmp/$side.d-failure" 1
    done
    same_after_timing D/failure d-failure.merged
    same D/failure d-failure.exit
    order=$(strip_timing "$tmp/cpp.d-failure.merged" | sed -n '1,4p' | tr '\n' '|')
    want='OUT|ERR|FAIL  budgets: exit status 3 (Xs)|RUN   budgets: sh -c echo OUT; echo ERR >&2; exit 3|'
    if [ "$order" != "$want" ]; then
        failed D/failure "order '$order', expected '$want'"
    fi

    # D/failure-split: the same failure with separate files, so stdout and
    # stderr are compared independently as well as merged.
    for side in cpp ocaml; do
        root=$(make_root "d-failure-split-$side")
        if [ "$side" = cpp ]; then bin=$cpp; else bin=$ocaml; fi
        run_in "$root" "$bin" "$tmp/$side.d-failure-split" gates run budgets -- \
            sh -c 'echo OUT; echo ERR >&2; exit 3'
        expect_exit "D/failure-split/$side" "$tmp/$side.d-failure-split" 1
    done
    same_after_timing D/failure-split d-failure-split.out
    same_after_timing D/failure-split d-failure-split.err
    same D/failure-split d-failure-split.exit

    # D/pty-success and D/pty-failure: stdout is a terminal, so RUN is flushed
    # before the child. The pty merges both streams.
    for kind in success failure; do
        case $kind in
        success)
            child='echo CHILD-OUT'
            want_exit=0
            ;;
        failure)
            child='echo OUT; echo ERR >&2; exit 3'
            want_exit=1
            ;;
        esac
        for side in cpp ocaml; do
            root=$(make_root "d-pty-$kind-$side")
            if [ "$side" = cpp ]; then bin=$cpp; else bin=$ocaml; fi
            run_pty "$root" "$bin" "$tmp/$side.d-pty-$kind" gates run budgets -- \
                sh -c "$child"
            expect_exit "D/pty-$kind/$side" "$tmp/$side.d-pty-$kind" "$want_exit"
        done
        same_after_timing "D/pty-$kind" "d-pty-$kind.pty"
        same "D/pty-$kind" "d-pty-$kind.exit"
        first=$(strip_timing "$tmp/cpp.d-pty-$kind.pty" | head -1 | tr -d '\r')
        case $first in
        "RUN   budgets: "*) ;;
        *) failed "D/pty-$kind" "first pty line '$first' is not RUN" ;;
        esac
    done
    report D 'redirected and pty ordering match on success and failure'
}

# F. Unreadable root: fatal, and the message names the path once as the C++
# does. A nested unreadable directory is the non-fatal case covered by C.
case_f() {
    local root want
    root="$tmp/f-walkroot"
    mkdir -p "$root"
    : >"$root/justfile"
    : >"$root/CMakeLists.txt"
    chmod 000 "$root"
    for side in cpp ocaml; do
        if [ "$side" = cpp ]; then bin=$cpp; else bin=$ocaml; fi
        run_in "$root" "$bin" "$tmp/$side.f" gates status
        expect_exit "F/$side" "$tmp/$side.f" 78
    done
    chmod 700 "$root"
    same F f.out
    same F f.err
    same F f.exit
    want="dread: cannot walk $root: Permission denied"
    if ! grep -qxF "$want" "$tmp/cpp.f.err"; then
        failed F "stderr does not name the root once: $(cat "$tmp/cpp.f.err")"
    fi
    report F 'unreadable root names the path once, exit 78'
}

# G. Missing root: the same fatal walk error with the ENOENT text and the path
# named once.
case_g() {
    local root want
    root="$tmp/g-missing-root"
    for side in cpp ocaml; do
        if [ "$side" = cpp ]; then bin=$cpp; else bin=$ocaml; fi
        run_in "$root" "$bin" "$tmp/$side.g" gates status
        expect_exit "G/$side" "$tmp/$side.g" 78
    done
    same G g.out
    same G g.err
    same G g.exit
    want="dread: cannot walk $root: No such file or directory"
    if ! grep -qxF "$want" "$tmp/cpp.g.err"; then
        failed G "stderr is not '$want': $(cat "$tmp/cpp.g.err")"
    fi
    report G 'missing root reports ENOENT with the path once, exit 78'
}

# H. Portability: the golden fixtures embed <root>, so a copy of the tree at a
# different path runs selftest clean. A fixture holding this checkout's
# absolute root passes here and fails from the copy.
case_h() {
    local root bin
    root="$tmp/h-copy"
    mkdir -p "$root"
    (cd "$repo" && tar -cf - \
        --exclude=./build \
        --exclude=./dreadtools/_build \
        --exclude=./.git .) | (cd "$root" && tar -xf -)
    bin="$repo/build/debug/dread"
    run_in "$root" "$bin" "$tmp/h" selftest
    expect_exit H "$tmp/h" 0
    if ! grep -q ' 0 skipped' "$tmp/h.out"; then
        failed H 'selftest did not report 0 skipped'
        cat "$tmp/h.out" >&2
        cat "$tmp/h.err" >&2
    fi
    if [ "$(cat "$tmp/h.exit")" != 0 ]; then
        cat "$tmp/h.out" >&2
        cat "$tmp/h.err" >&2
    fi
    report H 'selftest passes from a copy at another path'
}

# E. Compile-database filtering: assembly entries are not clang-tidy units. A
# database with only .S/.s entries must reach the zero-units SKIP, and a mixed
# database must lint the C++ entry alone (the assembly entry is first, so
# linting it would fail).
case_e() {
    root=$(make_root e)
    mkdir -p "$root/src" "$root/build/debug"
    : >"$root/src/good.cpp"
    printf '\t.intel_syntax noprefix\n' >"$root/src/entry.S"
    printf '\t.intel_syntax noprefix\n' >"$root/src/entry.s"
    # The temp tree is outside the repository, so it needs its own config:
    # without one clang-tidy reports "no checks enabled" and exits 1.
    printf "Checks: '-*,bugprone-*'\n" >"$root/.clang-tidy"
    for side in cpp ocaml; do
        if [ "$side" = cpp ]; then bin=$cpp; else bin=$ocaml; fi
        for fixture in asm-only mixed; do
            sed "s|@ROOT@|$root|g" "$here/fixtures/tidy-$fixture.json" \
                >"$root/build/debug/compile_commands.json"
            run_in "$root" "$bin" "$tmp/$side.e-$fixture" tidy \
                --compile-commands "$root/build/debug/compile_commands.json"
            expect_exit "E/$fixture/$side" "$tmp/$side.e-$fixture" 0
        done
    done
    if ! grep -q '^SKIP  tidy: no translation units in ' "$tmp/cpp.e-asm-only.out"; then
        failed E/asm-only 'assembly-only database did not SKIP with no translation units'
    fi
    if ! grep -qx 'PASS  tidy: 1 translation unit(s)' "$tmp/cpp.e-mixed.out"; then
        failed E/mixed 'mixed database did not lint exactly the C++ unit'
    fi
    same E e-asm-only.out
    same E e-asm-only.err
    same E e-asm-only.exit
    same E e-mixed.out
    same E e-mixed.err
    same E e-mixed.exit
    report E 'assembly entries ignored, C++ entry still linted'
}

if [ ! -x "$cpp" ]; then
    printf 'repro: C++ binary not executable: %s (set DREAD_CPP)\n' "$cpp" >&2
    exit 2
fi
if [ ! -x "$ocaml" ]; then
    printf 'repro: OCaml binary not executable: %s (build it first, or set DREAD_OCAML)\n' "$ocaml" >&2
    exit 2
fi

tmp=$(mktemp -d)
case_a
case_b
case_c
case_d
case_e
case_f
case_g
case_h

if [ "$failures" -ne 0 ]; then
    printf '\n%d repro comparison(s) failed\n' "$failures" >&2
    exit 1
fi
printf '\nall repro cases match\n'
