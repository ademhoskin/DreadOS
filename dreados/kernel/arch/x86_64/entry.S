.intel_syntax noprefix

/* Must match BOOT_STACK_SIZE in boot/main.cpp and EXIT_BOOT_FAILED in the
 * isa-debug-exit contract (docs/ci.md S5). */
.equ BOOT_STACK_SIZE, 65536
.equ EXIT_BOOT_FAILED, 2

.section .text.start, "ax"
.global _start
.type _start, @function
_start:
    cli
    cld
    lea     rsp, [rip + boot_stack + BOOT_STACK_SIZE]
    xor     ebp, ebp

    cmp     qword ptr [rip + boot_bss_sentinel], 0
    jne     .Lbad_sentinel

    call    kmain

.Lbad_sentinel:
    mov     edi, EXIT_BOOT_FAILED
    call    early_exit
.size _start, . - _start

.section .note.GNU-stack, "", @progbits
