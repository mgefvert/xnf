; -----------------------------------------------------------------------------
; Built-in ring-3 name prompt. The terminal supplies an edited, echoed line.
; Read and write use EBX for the descriptor, ECX for the buffer, and EDX for size.
; -----------------------------------------------------------------------------

bits 32
global _user_entry

SYS_WRITE     equ 1
PROCESS_EXIT  equ 2
SYS_READ      equ 3
SYSCALL_VECTOR equ 0x80
STDIN          equ 0
STDOUT         equ 1
LINE_BYTES     equ 64            ; At most 63 name bytes plus the newline.
PREFIX_BYTES   equ 6

section .text

_user_entry:
    sub esp, PREFIX_BYTES + LINE_BYTES + 2
    mov dword [esp], 'HELL'
    mov word [esp + 4], 'O '
    mov ebx, prompt
    mov ecx, prompt_end - prompt
    call .write

    mov eax, SYS_READ
    mov ebx, STDIN
    lea ecx, [esp + PREFIX_BYTES]
    mov edx, LINE_BYTES
    int SYSCALL_VECTOR
    test eax, eax
    jle .failed
    cmp byte [esp + PREFIX_BYTES + eax - 1], 10
    jne .greet
    dec eax

.greet:
    mov word [esp + PREFIX_BYTES + eax], 0x0a21 ; '!' and newline.
    mov ebx, esp
    lea ecx, [eax + PREFIX_BYTES + 2]
    call .write
    xor ebx, ebx
    jmp .exit
.failed:
    mov ebx, 1
.exit:
    mov eax, PROCESS_EXIT
    int SYSCALL_VECTOR
    ud2                         ; Exit does not return to the caller.

.write:
    mov edx, ecx
    mov ecx, ebx
    mov ebx, STDOUT
    mov eax, SYS_WRITE
    int SYSCALL_VECTOR
    ret

prompt: db 10, "Name? "
prompt_end:
