/*
 * DreadheadOS kernel image layout (docs/design.md S4.3).
 *
 * The image is linked at the bottom of the top 2 GiB so that -mcmodel=kernel
 * can reach every symbol with a 32-bit signed displacement. The kernel must
 * define _start inside its .text.start input section; this script places
 * .text.start first, so _start lands at the image base.
 *
 * Exported symbols: none. The script consumes _start from the kernel and
 * defines no other symbol; the kernel supplies every symbol it needs.
 *
 * Input sections that would make the image non-conforming are discarded:
 * unwinding tables, notes, comments, and static constructors. An ASSERT
 * rejects any surviving .init_array.
 */

OUTPUT_FORMAT(elf64-x86-64)
OUTPUT_ARCH(i386:x86-64)
ENTRY(_start)

PHDRS
{
    text   PT_LOAD FLAGS(5); /* R+X */
    rodata PT_LOAD FLAGS(4); /* R   */
    data   PT_LOAD FLAGS(6); /* RW  */
}

SECTIONS
{
    . = 0xffffffff80000000;

    /* Executable: _start must be the first thing in the first segment. */
    .text : ALIGN(0x1000)
    {
        KEEP(*(.text.start))
        *(.text .text.*)
    } :text

    /* Read-only, non-executable. */
    . = ALIGN(0x1000);
    .rodata : ALIGN(0x1000)
    {
        *(.rodata .rodata.*)
        *(.srodata .srodata.*)
    } :rodata

    /*
     * Writable, non-executable. The Limine request markers and the request
     * structs between them live here, in order, on 8-byte boundaries; the
     * protocol requires the markers on an 8-byte boundary and both markers and
     * requests in writable memory. They are separate output sections so the
     * link gate can inspect the permissions of the request section itself.
     */
    . = ALIGN(0x1000);
    .limine_requests_start : ALIGN(8)
    {
        KEEP(*(.limine_requests_start))
    } :data
    .limine_requests : ALIGN(8)
    {
        KEEP(*(.limine_requests))
    } :data
    .limine_requests_end : ALIGN(8)
    {
        KEEP(*(.limine_requests_end))
    } :data

    .data : ALIGN(0x1000)
    {
        *(.data .data.*)
        *(.sdata .sdata.*)
        *(.got .got.*)
    } :data

    /*
     * Fail the link instead of silently dropping static constructors. GNU ld
     * rejects SIZEOF() of a section that only appears in /DISCARD/, so the
     * .init_array input is collected here first; the ASSERT below then proves
     * it was empty. The /DISCARD/ rule remains the backstop and the documented
     * policy.
     */
    .init_array_check :
    {
        KEEP(*(.init_array .init_array.*))
    } :data

    /* Zero-initialised storage: NOBITS, mapped zero by the bootloader. */
    .bss : ALIGN(0x1000)
    {
        *(.bss .bss.*)
        *(COMMON)
    } :data

    /DISCARD/ :
    {
        *(.eh_frame)
        *(.eh_frame_hdr)
        *(.note*)
        *(.comment)
        *(.init_array .init_array.*)
        *(.ctors .ctors.*)
        *(.dtors .dtors.*)
    }
}

ASSERT(SIZEOF(.init_array_check) == 0, "no .init_array may survive the link")
ASSERT(_start == 0xffffffff80000000, "_start must be at the image base")
