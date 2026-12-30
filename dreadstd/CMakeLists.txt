# dreadstd -- a freestanding, ergonomic C++ toolkit for OS and datapath code.
#
# Header-only, zero-runtime-dependency C++23. Safety comes from types and compiler analyses, not
# from a verifier.
#
# This file owns the C++ build. The gate lives in the justfile (`just check`), because formatting,
# clang-tidy and the per-header compiles are shell pipelines, not build steps.

cmake_minimum_required(VERSION 3.25)

project(dreadstd LANGUAGES CXX)

# The ring's concurrency test is the only target that needs the platform thread library; the library
# headers themselves never use threads.
find_package(Threads REQUIRED)

# C++23, not a guess: the dialect the headers and the build are written against, and the one `just
# check-floor` compiles every header at with -pedantic-errors. Every header compiled there while the
# build still used C++26, and none used a C++26-only feature. C++23 keeps deducing this, if
# consteval, static operator(), multidimensional subscript and [[assume]]; constexpr placement new
# is C++26 and is given up, so Result keeps both arms instead of a union (design D6, 5.6b). Verified
# on clang 23.
#
# -std=c++23 and not gnu++23: GNU extensions buy nothing here.
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The library is headers only, so nothing is compiled for it: a consumer adds this directory and
# links `dreadstd`.
add_library(dreadstd INTERFACE)
target_include_directories(dreadstd INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(dreadstd INTERFACE cxx_std_23)

# Flags for OUR targets. Deliberately PRIVATE, not INTERFACE: a kernel consuming dreadstd sets its
# own -mcmodel, -mgeneral-regs-only and -mno-red-zone, and must not inherit the flags this project
# happens to develop with.
function(dreadstd_target_settings target)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror -fno-exceptions
                                             -fno-rtti)
    target_link_libraries(${target} PRIVATE dreadstd)
    target_compile_options(
        ${target} PRIVATE -include "${CMAKE_CURRENT_SOURCE_DIR}/include/dreadstd/prelude.hpp")
    target_precompile_headers(${target} PRIVATE
                              "${CMAKE_CURRENT_SOURCE_DIR}/include/dreadstd/prelude.hpp")
endfunction()

# Benchmarks measure; they do not gate. A benchmark that runs on every commit is one people stop
# reading, so this target is built and run by `just bench` only.
add_executable(bench bench/dispatch.cpp)
dreadstd_target_settings(bench)
target_compile_options(bench PRIVATE -O3)

# The TSC harness, hosted. `just bench-tsc` runs it; it compares its two numbers against
# bench/thresholds.txt and exits nonzero when a bound is crossed, and it is still not a `check`
# dependency: a bound on a shared machine is evidence to read, not a gate on every commit.
#
# The threshold table is embedded by `xxd -i` rather than opened at runtime. A bench that reads a
# path can be run from the wrong directory, or against an edited copy, and both look like a pass; a
# table compiled into the binary is the table in the commit that built it. `#embed` is C23/C++26 and
# this project is C++23, so the generator is xxd. The wrapper adds `constexpr` to the array, so the
# driver parses the table during compilation and a malformed row is a build error.
find_program(XXD_EXECUTABLE xxd REQUIRED)
set(BENCH_THRESHOLDS "${CMAKE_CURRENT_SOURCE_DIR}/bench/thresholds.txt")
set(BENCH_THRESHOLDS_INC "${CMAKE_CURRENT_BINARY_DIR}/thresholds_embed.inc")
add_custom_command(
    OUTPUT "${BENCH_THRESHOLDS_INC}"
    COMMAND
        "${CMAKE_COMMAND}" "-DXXD_EXECUTABLE=${XXD_EXECUTABLE}"
        "-DBENCH_THRESHOLDS=${BENCH_THRESHOLDS}" "-DBENCH_THRESHOLDS_INC=${BENCH_THRESHOLDS_INC}" -P
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_thresholds.cmake"
    DEPENDS "${BENCH_THRESHOLDS}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_thresholds.cmake"
    COMMENT "Embedding bench/thresholds.txt"
    VERBATIM)

add_executable(bench_tsc bench/tsc_bench.cpp "${BENCH_THRESHOLDS_INC}")
set_source_files_properties("${BENCH_THRESHOLDS_INC}" PROPERTIES HEADER_FILE_ONLY TRUE)
target_include_directories(bench_tsc PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
dreadstd_target_settings(bench_tsc)
target_compile_options(bench_tsc PRIVATE -O3)

add_executable(examples examples/smoke.cpp)
dreadstd_target_settings(examples)

add_executable(
    tests
    tests/test_addr.cpp
    tests/test_align.cpp
    tests/test_algo.cpp
    tests/test_arena.cpp
    tests/test_array.cpp
    tests/test_atomic.cpp
    tests/test_batch.cpp
    tests/test_bit.cpp
    tests/test_bitmap.cpp
    tests/test_byte_cast.cpp
    tests/test_cache.cpp
    tests/test_cache_line.cpp
    tests/test_contract.cpp
    tests/test_credits.cpp
    tests/test_debug_assert.cpp
    tests/test_debug_assert_release.cpp
    tests/test_defer.cpp
    tests/test_descriptor.cpp
    tests/test_endian.cpp
    tests/test_endpoint.cpp
    tests/test_flags.cpp
    tests/test_format.cpp
    tests/test_handle.cpp
    tests/test_hash.cpp
    tests/test_irq.cpp
    tests/test_large_pages.cpp
    tests/test_locked.cpp
    tests/test_math.cpp
    tests/test_mbuf.cpp
    tests/test_mem.cpp
    tests/test_mempool.cpp
    tests/test_mmio.cpp
    tests/test_narrow.cpp
    tests/test_nonnull.cpp
    tests/test_nonzero.cpp
    tests/test_nums.cpp
    tests/test_once.cpp
    tests/test_pages.cpp
    tests/test_panic.cpp
    tests/test_pool.cpp
    tests/test_reg.cpp
    tests/test_result.cpp
    tests/test_ring.cpp
    tests/test_seqlock.cpp
    tests/test_span.cpp
    tests/test_spinlock.cpp
    tests/test_stat_vector.cpp
    tests/test_str_view.cpp
    tests/test_time.cpp
    tests/test_traits.cpp
    tests/test_unit.cpp
    tests/test_wire.cpp)
# `Locked<T>`/`Guard` are annotated for clang's thread-safety analysis; the annotations are only
# checked where the option is on, so the one TU that uses them compiles with it.
set_source_files_properties(tests/test_locked.cpp PROPERTIES COMPILE_OPTIONS "-Wthread-safety")
# The prelude is force-included before this TU's `#undef NDEBUG`, so NDEBUG is cleared on the
# command line to make the macro see the same value.
set_source_files_properties(tests/test_debug_assert.cpp PROPERTIES COMPILE_OPTIONS "-UNDEBUG"
                                                                   SKIP_PRECOMPILE_HEADERS TRUE)

dreadstd_target_settings(tests)
# AFTER the settings above, because -Wpedantic (inside dreadstd_target_settings) re-enables the
# warning and the last flag wins: `DREADSTD_TRY` is a GNU statement expression, the only extension
# in the library and the only way to write early-return propagation without one. The headers never
# expand it, so the suppression is scoped to the test TU that uses it.
target_compile_options(tests PRIVATE -Wno-gnu-statement-expression-from-macro-expansion)
target_link_libraries(tests PRIVATE Threads::Threads)

# doctest is vendored under third_party/. SYSTEM so that -Werror can never fail on a header this
# project does not own, while the header is still parsed.
target_include_directories(tests SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party")

# doctest refuses to compile under -fno-exceptions without this.
target_compile_definitions(tests PRIVATE DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS)

# OPTIMIZATION IS THE POINT, not an afterthought. tests/test_contract.cpp asserts that a violated
# precondition kills the process, and the bug it guards against is the optimizer DELETING the check.
# At -O0 a deleted check and a working one behave identically, so a debug configure would pass while
# the shipped code is unsound.
#
# -O3 rather than -O2 because that is what Release compiles the library with: the test must be
# checking the code that ships, not a different optimization level that happens to be optimized.
# Forcing it here means no build type can make the test vacuous.
#
# The mutation preset is the one exception: it lowers this deliberately so mull's source locations
# map cleanly, and that build never stands in for the shipped one.
set(DREADSTD_TEST_OPT
    "-O3"
    CACHE STRING "Optimization flags for the tests target")
target_compile_options(tests PRIVATE ${DREADSTD_TEST_OPT})

enable_testing()
add_test(NAME dreadstd COMMAND tests)

# Compile-fail evidence: one test per guard, one file per header.
#
# A guard is a `static_assert` on a template argument, or a type constraint that refuses an
# instantiation, and no passing test can prove that a call is rejected -- so each guard gets a test
# that compiles one deliberately illegal instantiation and expects the compiler to refuse it.
# `WILL_FAIL` inverts the exit status: the compiler failing IS the pass. The TU is not a build
# target on purpose; it exists only to be rejected, and adding it to `tests` would break every build
# that does not expect the failure.
#
# This is narrow on purpose: one file per header, one test per guard, exactly one `CASE_*` macro
# defined per run so a single failure cannot mask the rest. A general compile-fail harness is a
# framework nobody has asked for yet.
function(dreadstd_compile_fail_tests source)
    foreach(guard IN LISTS ARGN)
        string(TOLOWER "${guard}" guard_name)
        add_test(
            NAME "compile_fail.${guard_name}"
            COMMAND
                ${CMAKE_CXX_COMPILER} -std=c++23 -fsyntax-only -Wno-unused-command-line-argument
                -I${CMAKE_CURRENT_SOURCE_DIR}/include -include
                ${CMAKE_CURRENT_SOURCE_DIR}/include/dreadstd/prelude.hpp -D${guard}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/compile_fail/${source})
        set_tests_properties("compile_fail.${guard_name}" PROPERTIES WILL_FAIL TRUE)
    endforeach()
endfunction()

# align.hpp: a wrong alignment is a `static_assert` on the template argument.
dreadstd_compile_fail_tests(
    align_guards.cpp
    CASE_ALIGN_UP_NOT_POW2
    CASE_ALIGN_DOWN_NOT_POW2
    CASE_CHECKED_ALIGN_UP_NOT_POW2
    CASE_ALIGN_UP_MASK_TRUNCATES
    CASE_ALIGN_DOWN_MASK_TRUNCATES
    CASE_CHECKED_ALIGN_UP_MASK_TRUNCATES)

# flags.hpp: the type is defined as much by what it refuses as by what it offers.
dreadstd_compile_fail_tests(
    flags_refusals.cpp
    CASE_FLAGS_NOT_AN_ENUM
    CASE_FLAGS_SIGNED_UNDERLYING
    CASE_FLAGS_CLASS_TYPE
    CASE_FLAGS_MIXED_ENUMS
    CASE_FLAGS_COMPARE_WORD
    CASE_FLAGS_SHIFT
    CASE_FLAGS_ARITHMETIC
    CASE_FLAGS_COMPLEMENT
    CASE_FLAGS_BOOL
    CASE_FLAGS_IMPLICIT_OUT
    CASE_FLAGS_IMPLICIT_IN
    CASE_FLAGS_MIXED_PACK
    CASE_FLAGS_WORD_OPERAND)

# addr.hpp: the address spaces are defined by what they refuse to convert to and combine with.
dreadstd_compile_fail_tests(
    addr_refusals.cpp
    CASE_ADDR_UNKNOWN_SPACE
    CASE_ADDR_IMPLICIT_IN
    CASE_ADDR_IMPLICIT_OUT
    CASE_ADDR_ADD_ADDR
    CASE_ADDR_SCALE
    CASE_ADDR_CROSS_SPACE
    CASE_ADDR_CROSS_SPACE_COMPARE
    CASE_ADDR_OFFSET_ON_LEFT
    CASE_PFN_BYTE_DISPLACE
    CASE_PFN_DIFFERENCE)

# large_pages.hpp: a large-page source is defined by the size and the node it can be asked for, and
# by being able to say what an address it handed out already is.
dreadstd_compile_fail_tests(
    large_pages_refusals.cpp
    CASE_LARGE_PAGES_FOUR_KIB_ONLY
    CASE_LARGE_PAGES_NO_NODE_OF
    CASE_LARGE_PAGES_POOL_FOREIGN_NODE
    CASE_LARGE_PAGES_POOL_FOREIGN_SIZE
    CASE_LARGE_PAGES_POOL_UNPROVEN_STORAGE
    CASE_LARGE_PAGES_POOL_FOREIGN_SLOT)

# str_view.hpp: the array constructor requires its last byte to be a terminator, so a non-terminated
# array is refused in constant evaluation.
dreadstd_compile_fail_tests(str_view_guards.cpp CASE_STRVIEW_NON_TERMINATED_ARRAY)

# byte_cast.hpp: a writable Span has no byte view, and a span element view admits only trivially
# copyable, at-most-const-qualified element types.
dreadstd_compile_fail_tests(byte_cast_guards.cpp CASE_AS_BYTE_SPAN_ON_SPAN
                            CASE_AS_CONST_BYTE_SPAN_NONTRIVIAL CASE_AS_CONST_BYTE_SPAN_VOLATILE)
