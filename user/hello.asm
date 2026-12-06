; -----------------------------------------------------------------------------
; Built-in freestanding user program for first ring-3 console output.
; The initial syscall ABI passes the number in EAX and arguments in EBX/ECX.
; -----------------------------------------------------------------------------

bits 32
global _user_entry

CONSOLE_WRITE equ 1
PROCESS_EXIT  equ 2
SYSCALL_VECTOR equ 0x80

section .text

_user_entry:
    mov eax, CONSOLE_WRITE
    mov ebx, message
    mov ecx, message_end - message
    int SYSCALL_VECTOR

    mov eax, PROCESS_EXIT
    xor ebx, ebx
    int SYSCALL_VECTOR
    ud2                         ; Exit does not return to the caller.

message: db "Hello from ring 3!", 10
message_end:
