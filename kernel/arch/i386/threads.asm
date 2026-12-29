; -----------------------------------------------------------------------------
; First entry to a software-switched kernel thread and explicit yield.
; The scheduler supplies an IRETD frame; C owns thread policy and lifetime.
; -----------------------------------------------------------------------------

BITS 32
extern _scheduler_run_current
global _scheduler_thread_entry
global _scheduler_yield
global _scheduler_switch_context

section .text

; IRETD enters with ESP at the top of the new stack, not at a cdecl call
; frame. Align the call site explicitly and never return to nonexistent code.
_scheduler_thread_entry:
    cld
    and esp, 0xFFFFFFF0
    call _scheduler_run_current
.halt:
    cli
    hlt
    jmp .halt

; A ring-0 interrupt gate saves EFLAGS and disables IRQs while selecting.
; IRETD restores the caller's IF and general registers on resumption.
_scheduler_yield:
    int 0x30
    ret

; The CPU consults the TSS for a privilege stack switch. A bitmap offset
; just beyond its limit denies ring-3 port I/O with IOPL zero.
TSS_ESP0  equ 4
TSS_SS0   equ 8
TSS_IOMAP equ 102

tss_init:
    mov eax, tss
    mov [gdt_tss + 2], ax
    shr eax, 16
    mov [gdt_tss + 4], al
    mov [gdt_tss + 7], ah
    mov word [tss + TSS_SS0], KERNEL_DATA_SELECTOR
    mov word [tss + TSS_IOMAP], TSS_BYTES
    mov ax, TSS_SELECTOR
    ltr ax
    ret

; cdecl (directory_physical, kernel_stack_top), with IF clear. Both CR3s
; share the current code and stack mappings, so selection can return in C.
_scheduler_switch_context:
    mov eax, [esp + 8]
    mov [tss + TSS_ESP0], eax
    mov eax, [esp + 4]
    mov edx, cr3
    cmp eax, edx
    je .done
    mov cr3, eax
.done:
    ret

section .bss
alignb 4
tss:
    resb TSS_BYTES
