cmake_minimum_required(VERSION 3.28)

# DreadheadOS monorepo superbuild. The root owns the kernel and its host tier;
# the CI harness under dreadtools/ is built by dune, not CMake.
project(dreadheados LANGUAGES CXX ASM)

option(DREAD_BUILD_KERNEL "Build the kernel image" ON)
option(DREAD_BUILD_HOST_TESTS "Build the host tier" ON)
option(DREAD_HOST_SANITIZE "Instrument the host tier with ASan and UBSan" OFF)
option(DREAD_SHAPE_GATE "Compile the counters the shape gate reads" OFF)

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR
        "DreadheadOS builds with clang (design S4.3); found ${CMAKE_CXX_COMPILER_ID} (${CMAKE_CXX_COMPILER})")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# Reuse object files across CI checkouts. The guest image carries ccache and
# persists its cache; a developer machine gets the same win for free.
find_program(DREAD_CCACHE NAMES ccache)
if(DREAD_CCACHE)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${DREAD_CCACHE}")
endif()

# ctest reads the test file from the top-level build directory, so testing is enabled
# here and the per-subproject tests are registered below it.
enable_testing()

add_subdirectory(dreados)
