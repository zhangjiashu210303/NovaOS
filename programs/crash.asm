BITS 64
; ---------------------------------------------------------------------------
; crash.asm — NVP fault-containment test.
;
; Prints one line, then writes to a non-canonical address on purpose.  The
; resulting #PF must be caught by NvpHandleFault and unwound back to the shell
; without disturbing the kernel.  Proves an NVP program cannot take the system
; down just because it has no isolation yet.
; ---------------------------------------------------------------------------

section .text
global nvp_main
nvp_main:
    push    r12
    sub     rsp, 48
    mov     r12, rcx

    lea     rcx, [rel msg]
    mov     rax, [r12 + 0x08]       ; api->print
    call    rax

    mov     rax, 0xFFFF800000000000 ; non-canonical, unmapped
    mov     qword [rax], 1          ; expected #PF here

    xor     ecx, ecx                ; not reached
    mov     rax, [r12 + 0x18]
    call    rax

    add     rsp, 48
    pop     r12
    ret

section .data
msg: db "About to fault on purpose (should not kill the kernel).", 10, 0
