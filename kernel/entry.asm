BITS 64

section .bss
align 16
boot_stack:
    resb 65536
boot_stack_top:

section .text
global EfiEntry
extern EfiMain

; UEFI x64 entry point: RCX = image handle, RDX = system table.
; Switch to a private stack, then enter the C++ kernel.
EfiEntry:
    mov     rsp, boot_stack_top
    and     rsp, -16
    sub     rsp, 32
    call    EfiMain

.hang:
    cli
    hlt
    jmp     .hang

; MSVC may emit stack-probe calls for large frames.  Our stacks are
; allocated in full, so a plain return is sufficient.
global __chkstk
__chkstk:
    ret

global cpu_halt
cpu_halt:
    cli
.h:
    hlt
    jmp     .h

global cpu_hlt
cpu_hlt:
    hlt
    ret

global cpu_cli
cpu_cli:
    cli
    ret

global cpu_sti
cpu_sti:
    sti
    ret

section .data
global _fltused
_fltused:
    dd 1
