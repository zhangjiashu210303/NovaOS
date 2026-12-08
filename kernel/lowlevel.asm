BITS 64

section .text

; Ring probe result slots, written by low-privilege payloads and read by the
; C++ probe driver.  win64 COFF symbols have no leading underscore.
extern g_ringObservedCpl
extern g_ringSyscallRet

; ---------------------------------------------------------------------------
; Port I/O
; ---------------------------------------------------------------------------
global inb
inb:
    mov     dx, cx
    in      al, dx
    movzx   eax, al
    ret

global inw
inw:
    mov     dx, cx
    in      ax, dx
    movzx   eax, ax
    ret

global ind
ind:
    mov     dx, cx
    in      eax, dx
    ret

global outb
outb:
    mov     r8b, dl
    mov     dx, cx
    mov     al, r8b
    out     dx, al
    ret

global outw
outw:
    mov     r8w, dx
    mov     dx, cx
    mov     ax, r8w
    out     dx, ax
    ret

global outd
outd:
    mov     r8d, edx
    mov     dx, cx
    mov     eax, r8d
    out     dx, eax
    ret

global io_wait
io_wait:
    out     0x80, al
    ret

global get_rsp
get_rsp:
    mov     rax, rsp
    ret

; Save the current register context into *saveSlot, load newRsp, then return
; into the restored context.  Called from C++ with the MSVC x64 ABI.
global context_switch
context_switch:
    push    rbp
    push    rbx
    push    r12
    push    r13
    push    r14
    push    r15
    pushfq
    mov     [rcx], rsp
    mov     rsp, rdx
    popfq
    pop     r15
    pop     r14
    pop     r13
    pop     r12
    pop     rbx
    pop     rbp
    ret

; Wait for the next interrupt instead of busy-polling.  STI makes the very
; next HLT wake on any enabled IRQ (timer, keyboard, mouse); an IRQ already
; pending at STI is delivered before HLT sleeps, so there is no lost-wakeup
; window.  This is the single biggest responsiveness fix on emulated targets:
; spinning through the shell loop performs port I/O on every iteration, which
; traps out of the TCG translation block and saturates the host CPU.
global cpu_idle
cpu_idle:
    sti
    hlt
    ret

global irq_save
irq_save:
    pushfq
    pop     rax
    cli
    ret

global irq_restore
irq_restore:
    push    rcx
    popfq
    ret

; ---------------------------------------------------------------------------
; Control registers / MSRs / CPUID / FPU
; ---------------------------------------------------------------------------
global read_cr0
read_cr0:
    mov     rax, cr0
    ret

global write_cr0
write_cr0:
    mov     cr0, rcx
    ret

global read_cr3
read_cr3:
    mov     rax, cr3
    ret

global write_cr3
write_cr3:
    mov     cr3, rcx
    ret

global read_cr4
read_cr4:
    mov     rax, cr4
    ret

global write_cr4
write_cr4:
    mov     cr4, rcx
    ret

global read_cr2
read_cr2:
    mov     rax, cr2
    ret

global read_msr
read_msr:
    mov     ecx, ecx
    rdmsr
    shl     rdx, 32
    or      rax, rdx
    ret

global write_msr
write_msr:
    mov     r8, rdx
    mov     ecx, ecx
    mov     eax, r8d
    shr     r8, 32
    mov     edx, r8d
    wrmsr
    ret

global read_tsc
read_tsc:
    rdtsc
    shl     rdx, 32
    or      rax, rdx
    ret

global cpuid_ex
cpuid_ex:
    push    rbx
    mov     r10, r8
    mov     eax, ecx
    mov     ecx, edx
    cpuid
    mov     [r10], eax
    mov     [r10 + 4], ebx
    mov     [r10 + 8], ecx
    mov     [r10 + 12], edx
    pop     rbx
    ret

global fpu_init
fpu_init:
    mov     rax, cr0
    and     rax, ~(1 << 2)      ; CR0.EM = 0
    or      rax, (1 << 1)       ; CR0.MP = 1
    mov     cr0, rax
    mov     rax, cr4
    or      rax, (1 << 9) | (1 << 10) ; OSFXSR | OSXMMEXCPT
    mov     cr4, rax
    fninit
    ret

global fxsave
fxsave:
    fxsave [rcx]
    ret

global fxrstor
fxrstor:
    fxrstor [rcx]
    ret

; ---------------------------------------------------------------------------
; GDT / IDT
; ---------------------------------------------------------------------------
global gdt_flush
gdt_flush:
    lgdt    [rcx]
    push    qword 0x08
    lea     rax, [rel .reload]
    push    rax
    db      0x48, 0xCB          ; retfq
.reload:
    mov     ax, 0x10
    mov     ds, ax
    mov     es, ax
    mov     fs, ax
    mov     gs, ax
    mov     ss, ax
    ret

global idt_load
idt_load:
    lidt    [rcx]
    ret

global ltr
ltr:
    mov     eax, ecx
    ltr     ax
    ret

; ---------------------------------------------------------------------------
; Memory / string routines (Microsoft x64 ABI)
; ---------------------------------------------------------------------------
; MSVC x64 ABI: rdi and rsi are non-volatile, so the string helpers that
; use them must save and restore them across the rep instructions.
global memcpy
memcpy:
    push    rdi
    push    rsi
    mov     rax, rcx
    mov     rdi, rcx
    mov     rsi, rdx
    mov     rcx, r8
    rep movsb
    pop     rsi
    pop     rdi
    ret

global memset
memset:
    push    rdi
    mov     r10, rcx
    mov     rdi, rcx
    mov     rcx, r8
    mov     al, dl
    rep stosb
    mov     rax, r10
    pop     rdi
    ret

global memset32
memset32:
    push    rdi
    mov     r10, rcx
    mov     rdi, rcx
    mov     eax, edx
    mov     rcx, r8
    rep stosd
    mov     rax, r10
    pop     rdi
    ret

global memmove
memmove:
    push    rdi
    push    rsi
    mov     rax, rcx
    cmp     rcx, rdx
    je      .done
    jb      .forward
    mov     r9, rcx
    sub     r9, rdx
    cmp     r9, r8
    jae     .forward
    ; backwards copy
    lea     rdi, [rcx + r8 - 1]
    lea     rsi, [rdx + r8 - 1]
    mov     rcx, r8
    std
    rep movsb
    cld
    jmp     .done
.forward:
    mov     rdi, rcx
    mov     rsi, rdx
    mov     rcx, r8
    rep movsb
.done:
    pop     rsi
    pop     rdi
    ret

global strlen
strlen:
    mov     rax, rcx
.next:
    cmp     byte [rax], 0
    je      .done
    inc     rax
    jmp     .next
.done:
    sub     rax, rcx
    ret

global memcmp
memcmp:
.loop:
    test    r8, r8
    je      .equal
    mov     al, [rcx]
    mov     dl, [rdx]
    cmp     al, dl
    jne     .diff
    inc     rcx
    inc     rdx
    dec     r8
    jmp     .loop
.diff:
    movzx   eax, al
    movzx   edx, dl
    sub     eax, edx
    ret
.equal:
    xor     eax, eax
    ret

global strcmp
strcmp:
.loop:
    mov     al, [rcx]
    mov     dl, [rdx]
    cmp     al, dl
    jne     .diff
    test    al, al
    je      .equal
    inc     rcx
    inc     rdx
    jmp     .loop
.diff:
    movzx   eax, al
    movzx   edx, dl
    sub     eax, edx
    ret
.equal:
    xor     eax, eax
    ret

global strncmp
strncmp:
    test    r8, r8
    je      .equal
.loop:
    mov     al, [rcx]
    mov     r9b, [rdx]
    cmp     al, r9b
    jne     .diff
    test    al, al
    je      .equal
    inc     rcx
    inc     rdx
    dec     r8
    jne     .loop
.equal:
    xor     eax, eax
    ret
.diff:
    movzx   eax, al
    movzx   r9d, r9b
    sub     eax, r9d
    ret

global strcpy
strcpy:
    mov     rax, rcx
.loop:
    mov     dl, [rdx]
    mov     [rcx], dl
    inc     rcx
    inc     rdx
    test    dl, dl
    jne     .loop
    ret

global strncpy
strncpy:
    mov     rax, rcx
.loop:
    test    r8, r8
    je      .done
    mov     dl, [rdx]
    mov     [rcx], dl
    inc     rcx
    inc     rdx
    dec     r8
    test    dl, dl
    jne     .loop
.pad:
    test    r8, r8
    je      .done
    mov     byte [rcx], 0
    inc     rcx
    dec     r8
    jmp     .pad
.done:
    ret

; ---------------------------------------------------------------------------
; setjmp / longjmp for PE programs
; ---------------------------------------------------------------------------
; Buffer layout (10 x 8 bytes):
;   0 rbx, 8 rbp, 16 rdi, 24 rsi, 32 r12, 40 r13, 48 r14, 56 r15,
;   64 rsp, 72 rip
global pe_setjmp
pe_setjmp:
    mov     [rcx + 0], rbx
    mov     [rcx + 8], rbp
    mov     [rcx + 16], rdi
    mov     [rcx + 24], rsi
    mov     [rcx + 32], r12
    mov     [rcx + 40], r13
    mov     [rcx + 48], r14
    mov     [rcx + 56], r15
    lea     rax, [rsp + 8]          ; rsp after this function returns
    mov     [rcx + 64], rax
    mov     rax, [rsp]              ; return address
    mov     [rcx + 72], rax
    xor     eax, eax
    ret

global pe_longjmp
pe_longjmp:
    mov     rbx, [rcx + 0]
    mov     rbp, [rcx + 8]
    mov     rdi, [rcx + 16]
    mov     rsi, [rcx + 24]
    mov     r12, [rcx + 32]
    mov     r13, [rcx + 40]
    mov     r14, [rcx + 48]
    mov     r15, [rcx + 56]
    mov     rsp, [rcx + 64]
    mov     eax, edx
    jmp     qword [rcx + 72]

; void stack_call(u64 newTop, void (*fn)());
; Move rsp onto a caller-provided stack and enter fn().  Never returns to the
; caller, so frames left on the previous stack are simply abandoned.
global stack_call
stack_call:
    mov     rsp, rcx
    and     rsp, -16
    xor     rbp, rbp
    xor     rbx, rbx
    call    rdx
    ud2

; ---------------------------------------------------------------------------
; Real privilege-ring transitions (IA-32e / long mode).
; ---------------------------------------------------------------------------

; u64 ring_current_cpl();
global ring_current_cpl
ring_current_cpl:
    mov     ax, cs
    and     eax, 3
    ret

; void ring_enter(u64 entry, u64 stack, u16 cs, u16 ss);
;   rcx = entry RIP, rdx = new RSP, r8 = CS selector (RPL = target ring),
;   r9  = SS selector (RPL = target ring).
; Build a synthetic IRETQ frame on the current ring-0 stack and return to an
; outer privilege level.  IA-32e IRET only requires CS.RPL > CPL and, for a
; non-conforming code segment, DPL == RPL; CPL 1 and 2 are honoured by the
; hardware even though most kernels use only 0 and 3.
global ring_enter
ring_enter:
    push    r9                 ; SS
    push    rdx                ; RSP
    push    qword 0x2          ; RFLAGS (IF=0, reserved bit 1 set)
    push    r8                 ; CS
    push    rcx                ; RIP
    iretq

; Payload executed at CPL 1/2.  It records CS&3, asks the kernel through the
; int 0x80 gate to echo the CPL back, then exits via SYS_EXIT (longjmp to R0).
global ring_probe_payload
ring_probe_payload:
    mov     ax, cs
    and     eax, 3
    mov     [rel g_ringObservedCpl], eax
    mov     eax, 1             ; SYS_GETCPL
    int     0x80
    mov     [rel g_ringSyscallRet], eax
    xor     eax, eax           ; SYS_EXIT
    int     0x80
    hlt
    jmp     $-1

; Payload that executes a CPL0-only instruction.  At CPL>0 with IOPL=0 the
; CLI faults with #GP, which the kernel records before returning to ring 0.
global ring_fault_payload
ring_fault_payload:
    mov     ax, cs
    and     eax, 3
    mov     [rel g_ringObservedCpl], eax
    cli                        ; #GP when CPL > IOPL(0)
    mov     dword [rel g_ringObservedCpl], 0xEEEEEEEE  ; not reached at CPL>0
    xor     eax, eax
    int     0x80
    hlt
    jmp     $-1

; ---------------------------------------------------------------------------
; CPUID.  MSVC has no x86-64 inline assembly, so the instruction lives here and
; every C++ call site goes through this trampoline.
;
;   void cpu_cpuid(u32 leaf, u32 sub, u32 out[4]);
;     rcx = leaf, rdx = sub, r8 = out
; ---------------------------------------------------------------------------
global cpu_cpuid
cpu_cpuid:
    push    rbx
    mov     eax, ecx
    mov     ecx, edx
    cpuid
    mov     [r8 + 0],  eax
    mov     [r8 + 4],  ebx
    mov     [r8 + 8],  ecx
    mov     [r8 + 12], edx
    pop     rbx
    ret

; ---------------------------------------------------------------------------
; Descriptor / segment helpers used when an application processor switches
; from the trampoline GDT to the kernel GDT.
;
;   void read_gdtr(void* out10);   void read_idtr(void* out10);
;   void gdt_load(void* dtr);      void load_cs(u16 selector);
;   void load_segments(u16 selector);
; ---------------------------------------------------------------------------
global read_cs
read_cs:
    xor     eax, eax
    mov     ax, cs
    ret

global ap_wakeup_stub
ap_wakeup_stub:
    iretq

global read_gdtr
read_gdtr:
    sgdt    [rcx]
    ret

global read_idtr
read_idtr:
    sidt    [rcx]
    ret

global gdt_load
gdt_load:
    lgdt    [rcx]
    ret

global load_cs
load_cs:
    push    rcx                 ; selector (low 16 bits are used)
    lea     rax, [rel .reloaded]
    push    rax
    db      0x48, 0xCB          ; retfq -> reload CS
.reloaded:
    ret

global load_segments
load_segments:
    mov     ax, cx
    mov     ds, ax
    mov     es, ax
    mov     ss, ax
    mov     fs, ax
    mov     gs, ax
    ret

; ---------------------------------------------------------------------------
; Application-processor start-up trampoline, copied verbatim to physical
; 0x6000 and entered by a STARTUP IPI with vector 0x06 (0x6000 >> 12).
;
; Every address inside the blob is written as
;       LB + (label - ap_trampoline_start)
; i.e. an assembly-time constant, because the difference between two labels in
; the same section is known during assembly.  That is deliberate: a symbol
; reference would become a link-time relocation pointing at the kernel image,
; and the copy at 0x6000 would then load a GDTR whose base is a kernel virtual
; address - the far jump into protected mode faults and the machine resets.
;
;   16-bit real mode -> protected mode (code descriptor base 0x6000)
;                    -> long mode through a far pointer in memory
;                    -> call the C entry with the AP index in RCX
;
; The data fields at the end are filled in by tramp_prepare() before the SIPI.
; ---------------------------------------------------------------------------
%define LB 0x6000
%define OFF(x) ((x) - ap_trampoline_start)

section .aptramp progbits align=16
global ap_trampoline_start
global ap_trampoline_end

ap_trampoline_start:
[bits 16]
    cli
    xor     ax, ax
    mov     ds, ax
    mov     es, ax
    mov     ss, ax
    mov     sp, 0x6000                  ; grows down below the blob
    lgdt    [LB + OFF(ap_gdtr)]
    mov     eax, cr0
    or      eax, 1                      ; PE
    mov     cr0, eax
    jmp     0x08:OFF(ap_pm_entry)       ; 32-bit CS has base 0x6000

[bits 32]
ap_pm_entry:
    mov     ax, 0x10
    mov     ds, ax
    mov     es, ax
    mov     fs, ax
    mov     gs, ax
    mov     ss, ax
    mov     eax, cr4
    or      eax, 0x20                   ; PAE
    mov     cr4, eax
    mov     eax, [LB + OFF(ap_cr3)]
    mov     cr3, eax
    mov     ecx, 0xC0000080             ; EFER
    rdmsr
    or      eax, 0x100                  ; LME
    wrmsr
    mov     eax, cr0
    or      eax, 0x80000001             ; PG | PE
    mov     cr0, eax
    jmp     far dword [LB + OFF(ap_far64)]

[bits 64]
ap_lm_entry:
    mov     ax, 0x10
    mov     ds, ax
    mov     es, ax
    mov     fs, ax
    mov     gs, ax
    mov     ss, ax
    mov     rsp, [LB + OFF(ap_stack)]
    xor     rbp, rbp
    mov     rcx, [LB + OFF(ap_index)]
    mov     rax, [LB + OFF(ap_entry)]
    call    rax
.hang:
    cli
    hlt
    jmp     .hang

align 8
ap_far64:
    dd      LB + OFF(ap_lm_entry)
    dw      0x18

align 16
ap_gdtr:
    dw      ap_gdt_end - ap_gdt - 1
    dq      LB + OFF(ap_gdt)
align 8
ap_gdt:
    dq      0x0000000000000000      ; null
    dq      0x00CF9A006000FFFF      ; 0x08: 32-bit code, base 0x6000, 4 GiB
    dq      0x00CF92000000FFFF      ; 0x10: data, base 0, 4 GiB
    dq      0x00AF9A000000FFFF      ; 0x18: 64-bit code, base 0
ap_gdt_end:

align 8
global ap_cr3
global ap_stack
global ap_entry
global ap_index
ap_cr3:     dq 0
ap_stack:   dq 0
ap_entry:   dq 0
ap_index:   dq 0
ap_trampoline_end:
