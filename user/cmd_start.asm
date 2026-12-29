; Enter freestanding C with a normal call frame, then exit through XNF.
bits 32
section .text
global _cmd_entry
extern _cmd_main
_cmd_entry:
    call _cmd_main
    mov ebx, eax
    mov eax, 2
    int 0x80
    ud2
