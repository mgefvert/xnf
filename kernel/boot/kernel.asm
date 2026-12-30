; 32-bit kernel entry: retain the loader handoff, then establish runtime state.
BITS 32
section .boot code align=16

KERNEL_CODE_SELECTOR equ 0x08
KERNEL_DATA_SELECTOR equ 0x10
TSS_SELECTOR equ 0x28
TSS_BYTES equ 104

extern _kernel_main
extern _boot_memory_check
extern __bss_start
extern __bss_end
extern __kernel_stack_top

start:
    cli
    cld
    lgdt [gdtr]
    ; The loader and kernel share selector numbers but own separate GDTs.
    jmp KERNEL_CODE_SELECTOR:kernel_entry

kernel_entry:
    mov ax, KERNEL_DATA_SELECTOR
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    ; The handoff's low stack is valid until the kernel validates its own
    ; extent. The loader is no longer called after this point.
    sub esp, 12               ; Keep the cdecl call site 16-byte aligned.
    push esi
    call _boot_memory_check
    mov esp, __kernel_stack_top

    mov edi, __bss_start
    mov ecx, __bss_end
    sub ecx, edi
    xor eax, eax
    rep stosb

    call tss_init
    call _interrupts_init
    call _kernel_main
.halt:
    cli
    hlt
    jmp .halt

align 8, db 0
gdt_start:
    dq 0
    dq 0x00CF9A000000FFFF      ; Flat ring-0 code.
    dq 0x00CF92000000FFFF      ; Flat ring-0 data.
    dq 0x00CFFA000000FFFF      ; Flat ring-3 code.
    dq 0x00CFF2000000FFFF      ; Flat ring-3 data.
gdt_tss:
    dw TSS_BYTES - 1
    dw 0
    db 0, 0x89, 0, 0           ; Present, ring 0, available 32-bit TSS.
gdtr:
    dw $ - gdt_start - 1
    dd gdt_start

%include "paging.asm"
%include "interrupts.asm"
%include "threads.asm"
