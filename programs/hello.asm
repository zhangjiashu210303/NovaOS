BITS 64
; ---------------------------------------------------------------------------
; hello.asm — a NovaOS Native Program (NVP)
;
; Entered by the NVP loader as:
;     void nvp_main(const NvpApi* api);      ; MS x64 ABI: api in RCX
;
; It talks to the kernel only through the NvpApi table.  There is no MZ/PE
; header, no import table, no CRT and no Win32 call anywhere in this file.
;
; NvpApi offsets (see kernel/nvp.h):
;   0x08 print(const char*)     0x10 print_int(i64)    0x18 exit(int)
;   0x20 ticks()                0x28 alloc(u64)         0x30 free(void*)
;   0x38 width()                0x40 height()          0x48 color(r,g,b)
;   0x50 fill(x,y,w,h,color)
; ---------------------------------------------------------------------------

section .text
global nvp_main
nvp_main:
    push    r12
    sub     rsp, 48                 ; 32-byte shadow space + 16-byte alignment
    mov     r12, rcx                ; r12 = const NvpApi*

    lea     rcx, [rel msg_banner1]
    mov     rax, [r12 + 0x08]       ; api->print
    call    rax

    lea     rcx, [rel msg_banner2]
    mov     rax, [r12 + 0x08]
    call    rax

    lea     rcx, [rel msg_display]
    mov     rax, [r12 + 0x08]
    call    rax

    mov     rax, [r12 + 0x38]       ; api->width()
    call    rax
    movsxd  rcx, eax
    mov     rax, [r12 + 0x10]       ; api->print_int
    call    rax

    lea     rcx, [rel msg_x]
    mov     rax, [r12 + 0x08]
    call    rax

    mov     rax, [r12 + 0x40]       ; api->height()
    call    rax
    movsxd  rcx, eax
    mov     rax, [r12 + 0x10]
    call    rax

    lea     rcx, [rel msg_done]
    mov     rax, [r12 + 0x08]
    call    rax

    xor     ecx, ecx                ; api->exit(0) — never returns
    mov     rax, [r12 + 0x18]
    call    rax

    ; Unreachable; kept so a future exit() that returned would not fall off.
    add     rsp, 48
    pop     r12
    xor     eax, eax
    ret

section .data
msg_banner1: db "Hello from a native .NVP program.", 10, 0
msg_banner2: db "No MZ/PE header, no imports, no Win32 layer.", 10, 0
msg_display: db "Display: ", 0
msg_x:       db " x ", 0
msg_done:    db 10, "Reached api->exit(0); returning to the kernel.", 10, 0
