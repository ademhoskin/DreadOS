# dreados — the kernel subproject.
#
# Configured by the root superbuild, which owns the toolchain check, the language
# standard level and the DREAD_* options. Everything below is kernel-specific:
# the kernel flag set (design S4.3), the image link, and the arch-free host tier.

# The gate compiles TUs with the kernel flag set, so warnings are fatal here.
set(DREAD_WARNINGS
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wconversion
    -Wsign-conversion
    -Wundef
    -Wformat=2
    -Werror)

# The kernel link contract (README.md). Changing this list is a design change.
set(DREAD_KERNEL_FLAGS_CXX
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
    -masm=intel)

# The subset that means anything for the assembler. The C++-only flags above
# are rejected as unused arguments under -Werror.
set(DREAD_KERNEL_FLAGS_ASM
    -ffreestanding
    -mno-red-zone
    -mcmodel=kernel
    -mgeneral-regs-only
    -ffunction-sections
    -fdata-sections
    -fno-pie)

if(DREAD_BUILD_KERNEL)
    file(GLOB_RECURSE DREAD_KERNEL_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/*.cc"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/*.S")

    if(DREAD_KERNEL_SOURCES)
        if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/kernel/linker.ld")
            message(FATAL_ERROR "kernel sources exist but dreados/kernel/linker.ld does not")
        endif()

        # The mem* TU compiles with -fno-builtin, or a naive memcpy is optimised
        # into a call to itself (design S4.3).
        foreach(source IN LISTS DREAD_KERNEL_SOURCES)
            if(source MATCHES "/mem\\.(cpp|cc|S)$")
                set_source_files_properties("${source}" PROPERTIES COMPILE_OPTIONS "-fno-builtin")
            endif()
        endforeach()

        add_executable(vmlinux ${DREAD_KERNEL_SOURCES})
        target_compile_options(vmlinux PRIVATE
            "$<$<COMPILE_LANGUAGE:CXX>:${DREAD_WARNINGS};${DREAD_KERNEL_FLAGS_CXX}>"
            "$<$<COMPILE_LANGUAGE:ASM>:${DREAD_KERNEL_FLAGS_ASM}>")
        target_compile_definitions(vmlinux PRIVATE DREAD_KERNEL=1)
        if(DREAD_SHAPE_GATE)
            target_compile_definitions(vmlinux PRIVATE DREAD_SHAPE_GATE=1)
        endif()
        target_include_directories(vmlinux PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}"
            "${CMAKE_SOURCE_DIR}/dreadstd/include"
            "${CMAKE_SOURCE_DIR}/external/limine")
        target_link_options(vmlinux PRIVATE
            -nostdlib
            -static
            -no-pie
            -Wl,--build-id=none
            -Wl,--gc-sections
            -Wl,-z,max-page-size=0x1000
            -Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/kernel/linker.ld)
        set_target_properties(vmlinux PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
            LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/kernel/linker.ld")
    else()
        message(STATUS "dread: no kernel sources yet; the build is configure-only")
        add_custom_target(vmlinux COMMAND ${CMAKE_COMMAND} -E echo "dread: no kernel sources yet")
    endif()
endif()

if(DREAD_BUILD_HOST_TESTS)
    # The host tier: everything under kernel/ that must also compile hosted
    # (design S10, D11). boot/mm holds boot-only allocators with no arch
    # dependency, so it is hosted-testable too; the rest of boot/, arch/ and
    # entry.cpp are excluded by construction.
    file(GLOB_RECURSE DREAD_HOSTABLE_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/boot/mm/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/boot/mm/*.cc"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/mm/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/mm/*.cc"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/net/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/net/*.cc"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/sched/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/sched/*.cc"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/sys/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/sys/*.cc"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/lib/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/kernel/lib/*.cc")

    if(DREAD_HOSTABLE_SOURCES)
        add_library(dread_core_host STATIC ${DREAD_HOSTABLE_SOURCES})
        target_include_directories(dread_core_host PUBLIC
            "${CMAKE_CURRENT_SOURCE_DIR}"
            "${CMAKE_SOURCE_DIR}/dreadstd/include")
        target_compile_definitions(dread_core_host PUBLIC DREAD_HOSTED=1)
        target_compile_options(dread_core_host PRIVATE ${DREAD_WARNINGS})
        if(DREAD_HOST_SANITIZE)
            target_compile_options(dread_core_host PUBLIC
                -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(dread_core_host INTERFACE -fsanitize=address,undefined)
        endif()
    endif()

    file(GLOB DREAD_HOST_TEST_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/host/*.cpp")

    if(DREAD_HOST_TEST_SOURCES)
        foreach(source IN LISTS DREAD_HOST_TEST_SOURCES)
            get_filename_component(test_name "${source}" NAME_WE)
            add_executable(${test_name} "${source}")
            target_compile_options(${test_name} PRIVATE ${DREAD_WARNINGS})
            target_include_directories(${test_name} SYSTEM PRIVATE
                "${CMAKE_SOURCE_DIR}/dreadstd/third_party"
                "${CMAKE_SOURCE_DIR}/dreadstd/tests")
            # The death tests fork; an inherited doctest handler would catch the
            # child's trap and report it as a failure, so the child must die by
            # signal for the parent's WIFSIGNALED check to mean anything.
            target_compile_definitions(${test_name} PRIVATE DOCTEST_CONFIG_NO_POSIX_SIGNALS)
            if(TARGET dread_core_host)
                target_link_libraries(${test_name} PRIVATE dread_core_host)
            endif()
            if(DREAD_HOST_SANITIZE)
                target_compile_options(${test_name} PRIVATE
                    -fsanitize=address,undefined -fno-omit-frame-pointer)
                target_link_options(${test_name} PRIVATE -fsanitize=address,undefined)
            endif()
            add_test(NAME ${test_name} COMMAND ${test_name})
        endforeach()
    else()
        message(STATUS "dread: no tests/host sources yet; the host tier has no tests")
    endif()
endif()
