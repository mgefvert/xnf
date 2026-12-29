; Ring-3 probe of named file access, independent offsets, EOF and close.
bits 32
section .rodata
global _user_fileio_start, _user_fileio_end

%macro expect 1
    cmp eax, %1
    jne .bad
%endmacro

%macro open 2
    mov eax, 4
    lea ebx, [esi + %1 - .base]
    mov ecx, %1 %+ _end - %1
    int 0x80
    expect %2
%endmacro

%macro read 2
    mov eax, 3
    mov ebx, %1
    mov ecx, esp
    mov edx, %2
    int 0x80
%endmacro

%macro close 2
    mov eax, 5
    mov ebx, %1
    int 0x80
    expect %2
%endmacro

_user_fileio_start:
    call .base
.base:
    pop esi
    sub esp, 256

    mov eax, 4
    mov ebx, 0x10000        ; Readable to the kernel, supervisor-only to the caller.
    mov ecx, 5
    int 0x80
    expect -14
    open .missing_drive, -19
    open .missing_file, -2
    open .relative, -22
    open .lower, 3
    open .upper, 4

    read 3, 4
    expect 4
    cmp dword [esp], 'Welc'
    jne .bad
    read 4, 8
    expect 8
    cmp dword [esp], 'Welc'
    jne .bad
    cmp dword [esp + 4], 'ome '
    jne .bad
    read 3, 256
    test eax, eax
    jle .bad
    cmp dword [esp], 'ome '
    jne .bad
    read 3, 1
    expect 0

    mov eax, 1
    mov ebx, 3
    mov ecx, esp
    mov edx, 1
    int 0x80
    expect -9
    close 3, 0
    close 3, -9
    read 3, 1
    expect -9
    open .lower, 3         ; The just-closed slot is reusable.
    read 3, 256
    test eax, eax
    jle .bad
    mov edx, eax
    mov eax, 1
    mov ebx, 1
    mov ecx, esp
    int 0x80
    cmp eax, edx
    jne .bad
    close 3, 0

    mov eax, 1
    mov ebx, 1
    lea ecx, [esi + .success - .base]
    mov edx, .success_end - .success
    int 0x80
    expect .success_end - .success
    mov eax, 2             ; Descriptor 4 is still open at process exit.
    xor ebx, ebx
    int 0x80
.bad:
    ud2

.missing_drive: db 'sys:', 92, 'readme.txt'
.missing_drive_end:
.missing_file: db 'boot:', 92, 'absent.txt'
.missing_file_end:
.relative: db 'boot:readme.txt'
.relative_end:
.lower: db 'boot:', 92, 'readme.txt'
.lower_end:
.upper: db 'BOOT:', 92, 'README.TXT'
.upper_end:
.success: db "Boot volume syscalls OK", 10
.success_end:
_user_fileio_end:
