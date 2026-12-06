; -----------------------------------------------------------------------------
; Position-independent ring-3 fixture. It stays runnable until the guest stops
; and checks that timer interrupts preserve its stack, selectors and flags.
; -----------------------------------------------------------------------------

bits 32
section .rodata
global _user_preempt_start, _user_preempt_end

_user_preempt_start:
    xor eax, eax
    mov ds, ax                  ; IRQ0 must establish its own kernel segments.
    mov fs, ax
    xor ebx, ebx                ; IRQ0 trace records forward progress in EBX.
    push dword 0x1A2B3C4D
    std
.loop:
    inc ebx
    cmp dword [esp], 0x1A2B3C4D
    jne .bad_frame
    mov ax, ds
    test ax, ax
    jne .bad_frame
    mov ax, fs
    test ax, ax
    jne .bad_frame
    mov ax, es
    cmp ax, 0x23
    jne .bad_frame
    pushfd
    pop eax
    and eax, 0x3600            ; IOPL must be zero, with IF and DF set.
    cmp eax, 0x0600
    jne .bad_frame
    jmp .loop
.bad_frame:
    ud2
_user_preempt_end:
