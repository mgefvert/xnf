; Stage 1 loads the bounded loader and its manifest into conventional RAM.
BITS 16
ORG 0x7C00

    cli
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    mov [drive], dl
    sti

    mov bx, 0x55AA
    mov ah, 0x41
    push ds
    int 0x13
    pop ds
    jc disk_error
    cmp bx, 0xAA55
    jne disk_error
    test cx, 1                 ; EDD capability bit for extended reads.
    jz disk_error

    mov si, dap
    mov ah, 0x42
    mov dl, [drive]
    push ds
    int 0x13
    pop ds
    jc disk_error
    mov dl, [drive]
    jmp 0:0x8000

disk_error:
    cli
    mov ax, 0xB800
    mov es, ax
    mov word [es:0], 0x0C45   ; Red E for an EDD failure.
.halt:
    hlt
    jmp .halt

drive: db 0
align 4, db 0
dap:
    db 0x10, 0
    dw 16, 0x8000, 0           ; 8 KiB at 0000:8000, within one DMA window.
    dq 1

times 510 - ($ - $$) db 0
dw 0xAA55
