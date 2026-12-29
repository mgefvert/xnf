; Enter freestanding C with a normal call frame, then exit through XNF.
bits 32
section .text
global _user_start
extern _user_main
_user_start:
    call _user_main
    mov ebx, eax
    mov eax, 2
    int 0x80
    ud2
