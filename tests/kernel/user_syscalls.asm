; -----------------------------------------------------------------------------
; Ring-3 syscall and fault probes copied into private process address spaces.
; The success line requires every syscall to return the expected value.
; -----------------------------------------------------------------------------

bits 32
section .rodata
global _user_bad_write_start, _user_bad_write_end
global _user_page_fault_start, _user_page_fault_end
global _user_instruction_fault_start, _user_instruction_fault_end
global _user_write_exit_start, _user_write_exit_end

%macro expect_call 5
    mov eax, %1
    mov ebx, %2
    mov ecx, %3
    mov edx, %4
    int 0x80
    cmp eax, %5
    jne .bad
%endmacro

_user_bad_write_start:
    expect_call 1, 1, 0, 1, -14
    expect_call 1, 1, 0x10000, 1, -14     ; Present supervisor-only kernel page.
    expect_call 1, 1, 0x10001000, 1, -14  ; Unmapped user page.
    expect_call 1, 1, 0x10000fff, 2, -14  ; Starts in text and crosses into a hole.
    expect_call 1, 1, 0xffffffff, 2, -14  ; End would wrap in 32-bit arithmetic.
    expect_call 1, 1, 0, 257, -22
    expect_call 1, 1, 0, 0, 0
    expect_call 3, 0, 0x10000000, 1, -14 ; Console read needs a writable destination.
    expect_call 3, 0, 0x103fffff, 2, -14 ; One stack byte followed by an unmapped page.
    expect_call 3, 0, 0, 257, -22
    expect_call 3, 0, 0, 0, 0
    expect_call 3, 1, 0, 0, -9      ; stdout is write-only.
    expect_call 3, 2, 0, 0, -9      ; stderr is write-only.
    expect_call 1, 0, 0, 0, -9      ; stdin is read-only.
    expect_call 1, 3, 0, 0, -9
    expect_call 3, -1, 0, 0, -9
    mov eax, 99
    int 0x80
    cmp eax, -38
    jne .bad

    call .position
.position:
    pop ecx
    add ecx, .message - .position
    mov eax, 1
    mov ebx, 2                       ; Verify stderr can write to the console.
    mov edx, .message_end - .message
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

_user_write_exit_start:
    call .position
.position:
    pop ecx
    add ecx, .message - .position
    mov eax, 1
    mov ebx, 1
    mov edx, .end_message - .message
    int 0x80
    cmp eax, .end_message - .message
    jne .bad
    mov eax, 2
    xor ebx, ebx
    int 0x80
.bad:
    ud2
.message: db "Write and exit OK", 10
.end_message:
_user_write_exit_end:
