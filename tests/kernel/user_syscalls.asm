; -----------------------------------------------------------------------------
; Ring-3 syscall and fault probes copied into private process address spaces.
; The success line requires every syscall to return the expected value.
; -----------------------------------------------------------------------------

bits 32
section .rodata
global _user_bad_write_start, _user_bad_write_end
global _user_page_fault_start, _user_page_fault_end
global _user_instruction_fault_start, _user_instruction_fault_end

%macro expect_write 3
    mov eax, 1
    mov ebx, %1
    mov ecx, %2
    int 0x80
    cmp eax, %3
    jne .bad
%endmacro

_user_bad_write_start:
    expect_write 0, 1, -14
    expect_write 0x10000, 1, -14     ; Present supervisor-only kernel page.
    expect_write 0x10001000, 1, -14  ; Unmapped user page.
    expect_write 0x10000fff, 2, -14  ; Starts in text and crosses into a hole.
    expect_write 0xffffffff, 2, -14  ; End would wrap in 32-bit arithmetic.
    expect_write 0, 257, -22
    expect_write 0, 0, 0
    mov eax, 99
    int 0x80
    cmp eax, -38
    jne .bad

    call .position
.position:
    pop ebx
    add ebx, .message - .position
    mov eax, 1
    mov ecx, .message_end - .message
    int 0x80
    cmp eax, .message_end - .message
    jne .bad
    mov eax, 2
    mov ebx, 7
    int 0x80
.bad:
    ud2
.message: db "Bad pointers rejected", 10
.message_end:
_user_bad_write_end:

_user_page_fault_start:
    mov eax, [0x10000]         ; User read of a present supervisor mapping.
    ud2
_user_page_fault_end:

_user_instruction_fault_start:
    ud2
_user_instruction_fault_end:
