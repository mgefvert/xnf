; -----------------------------------------------------------------------------
; Built-in ring-3 name prompt with bounded line editing and an atomic greeting.
; The initial syscall ABI passes the number in EAX and arguments in EBX/ECX.
; -----------------------------------------------------------------------------

bits 32
global _user_entry

CONSOLE_WRITE equ 1
PROCESS_EXIT  equ 2
CONSOLE_READ  equ 3
SYSCALL_VECTOR equ 0x80
NAME_MAX       equ 63
PREFIX_BYTES   equ 6
INPUT_BYTE     equ PREFIX_BYTES + NAME_MAX + 2

section .text

_user_entry:
    sub esp, INPUT_BYTE + 1
    mov dword [esp], 'HELL'
    mov word [esp + 4], 'O '
    xor esi, esi                 ; Name length, excluding the greeting prefix.
    mov ebx, prompt
    mov ecx, prompt_end - prompt
    call .write

.read:
    mov eax, CONSOLE_READ
    lea ebx, [esp + INPUT_BYTE]
    mov ecx, 1
    int SYSCALL_VECTOR
    cmp eax, 1
    jne .failed
    mov al, [esp + INPUT_BYTE]
    cmp al, 10
    je .greet
    cmp al, 8
    je .backspace
    cmp al, ' '
    jb .read
    cmp esi, NAME_MAX
    jae .read
    mov [esp + PREFIX_BYTES + esi], al
    inc esi
.echo:
    lea ebx, [esp + INPUT_BYTE]
    mov ecx, 1
    call .write
    jmp .read

.backspace:
    test esi, esi
    jz .read
    dec esi
    jmp .echo

.greet:
    lea ebx, [esp + INPUT_BYTE]   ; Echo Enter before printing the greeting.
    mov ecx, 1
    call .write
    mov word [esp + PREFIX_BYTES + esi], 0x0a21 ; '!' and newline.
    mov ebx, esp
    lea ecx, [esi + PREFIX_BYTES + 2]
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
    mov eax, CONSOLE_WRITE
    int SYSCALL_VECTOR
    ret

prompt: db 10, "Name? "
prompt_end:
