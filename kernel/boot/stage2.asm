; Stage 2 owns BIOS calls and copies validated payloads above conventional RAM.
BITS 16
section .loader code

; COFF has no 16-bit absolute relocations. The linker fixes this section
; at 0x8000, so same-section real-mode operands can use constant offsets.
%define LOW(label) (0x8000 + label - $$)
MANIFEST equ 0x9E00
BUFFER equ 0x10000
STACK_TOP equ 0x7C00
CODE32 equ 0x08
DATA32 equ 0x10
CODE16 equ 0x18
DATA16 equ 0x20
E820_ENTRY_SIZE equ 24
E820_MAX_ENTRIES equ 32

; Disk and handoff layouts mirror BootManifest and BootInfo in boot_info.h.
struc Manifest
    .magic: resd 1
    .kernel_base: resd 1
    .kernel_lba: resq 1
    .kernel_size: resd 1
    .kernel_end: resd 1
    .module_lba: resq 1
    .module_size: resd 1
endstruc
BOOT_INFO_MODULE_BASE equ 4
BOOT_INFO_MODULE_SIZE equ 8

extern _stage2_validate
global stage2_map, stage2_map_count, stage2_map_failed, stage2_validate_entry
global memory_detect_response_size

    cli
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, STACK_TOP
    mov [LOW(drive)], dl
    sti

    ; CPUID availability and family check precede any i686 C code.
    pushfd
    pop ecx
    mov eax, ecx
    xor eax, 1 << 21
    push eax
    popfd
    pushfd
    pop eax
    push ecx
    popfd
    xor eax, ecx
    test eax, 1 << 21
    jz unsupported_cpu
    mov eax, 1
    cpuid
    shr eax, 8
    and eax, 0xF
    cmp eax, 6
    jb unsupported_cpu

    call memory_detect
    setc [LOW(stage2_map_failed)]
    cli

    ; Fast A20 gate: bit 1 enables A20, bit 0 would reset the machine.
    in al, 0x92
    or al, 2
    and al, 0xFE
    out 0x92, al

    lgdt [LOW(gdtr)]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp dword CODE32:validate

unsupported_cpu:
    mov si, LOW(cpu_message)
.print:
    lodsb
    test al, al
    jz halt
    mov ah, 0x0E
    mov bx, 7
    push ds
    push si
    int 0x10
    pop si
    pop ds
    jmp .print

disk_error:
    mov ax, 0xB800
    mov es, ax
    mov word [es:0], 0x0C45
halt:
    cli
.loop:
    hlt
    jmp .loop

memory_detect:
    xor ebx, ebx               ; BIOS continuation token, zero for first call.
.next:
    cmp word [LOW(stage2_map_count)], E820_MAX_ENTRIES
    jae .failure
    imul di, [LOW(stage2_map_count)], E820_ENTRY_SIZE
    add di, LOW(stage2_map)
    mov dword [es:di + 20], 1  ; Request extended attributes.
    mov eax, 0xE820
    mov edx, 0x534D4150        ; SMAP signature.
    mov ecx, E820_ENTRY_SIZE
    push ds
    push es
    push di
    int 0x15
    pop di
    pop es
    pop ds
    jc .failure
    cmp eax, 0x534D4150
    jne .failure
memory_detect_response_size:
    cmp ecx, 20
    jne .extended
    mov dword [es:di + 20], 1  ; Legacy records are enabled.
    jmp .ready
.extended:
    cmp ecx, E820_ENTRY_SIZE
    jne memory_detect.failure
.ready:
    inc word [LOW(stage2_map_count)]
    test ebx, ebx
    jnz memory_detect.next
    clc
    ret
memory_detect.failure:
    stc
    ret

BITS 32
validate:
    mov ax, DATA32
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov esp, STACK_TOP
    cld
    sub esp, 8
    push boot_info
    push MANIFEST
stage2_validate_entry:
    call _stage2_validate
    add esp, 16

    ; Verify A20 by toggling a loader-owned low byte and reading its possible
    ; alias. Restore the byte and never write to the high probe address.
    mov al, [a20_probe]
    mov ah, [a20_probe + 0x100000]
    not ah
    mov [a20_probe], ah
    cmp [a20_probe + 0x100000], ah
    mov [a20_probe], al
    je a20_error

    mov eax, [MANIFEST + Manifest.kernel_base]
    mov [destination], eax
    mov eax, [MANIFEST + Manifest.kernel_size]
    mov [remaining], eax
    mov eax, [MANIFEST + Manifest.kernel_lba]
    mov [dap_lba], eax
    mov eax, [MANIFEST + Manifest.kernel_lba + 4]
    mov [dap_lba + 4], eax
    jmp CODE16:return_to_bios

a20_error:
    mov word [0xB8000], 0x0C41 ; A for A20 gate failure.
    cli
.halt:
    hlt
    jmp .halt

copy_chunk:
    mov ax, DATA32
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov esp, STACK_TOP
    cld
    mov esi, BUFFER
    mov edi, [destination]
    mov ecx, [copy_bytes]
    rep movsb
    mov [destination], edi
    mov eax, [copy_bytes]
    sub [remaining], eax
    jnz .next
    cmp byte [loading_module], 0
    jne handoff

    inc byte [loading_module]
    mov eax, [boot_info + BOOT_INFO_MODULE_BASE]
    mov [destination], eax
    mov eax, [boot_info + BOOT_INFO_MODULE_SIZE]
    mov [remaining], eax
    mov eax, [MANIFEST + Manifest.module_lba]
    mov [dap_lba], eax
    mov eax, [MANIFEST + Manifest.module_lba + 4]
    mov [dap_lba + 4], eax
    jmp CODE16:return_to_bios
.next:
    movzx eax, word [read_sectors]
    add [dap_lba], eax
    adc dword [dap_lba + 4], 0
    jmp CODE16:return_to_bios

handoff:
    ; Clear the tail of the module's final frame before giving it to VMM.
    mov ecx, edi
    neg ecx
    and ecx, 4095
    xor eax, eax
    rep stosb
    mov esi, boot_info         ; Versioned boot info, paging and IF off.
    jmp [MANIFEST + Manifest.kernel_base]

BITS 16
return_to_bios:
    ; Load 64 KiB descriptors before clearing PE so BIOS sees real-mode limits.
    mov ax, DATA16
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov eax, cr0
    and eax, ~1
    mov cr0, eax
    jmp 0:LOW(read_chunk)

read_chunk:
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, STACK_TOP
    mov eax, [LOW(remaining)]
    cmp eax, 32768
    jbe .size_ready
    mov eax, 32768
.size_ready:
    mov [LOW(copy_bytes)], eax
    add eax, 511
    shr eax, 9
    mov [LOW(read_sectors)], ax
    mov [LOW(dap_count)], ax
    mov dl, [LOW(drive)]
    mov si, LOW(dap)
    mov ah, 0x42
    push ds
    sti
    int 0x13
    cli
    pop ds
    jc disk_error
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp dword CODE32:copy_chunk

cpu_message: db "Unsupported CPU: i686 required", 0
drive: db 0
a20_probe: db 0
loading_module: db 0
align 4, db 0
destination: dd 0
remaining: dd 0
copy_bytes: dd 0
read_sectors: dw 0
align 4, db 0
dap:
    db 0x10, 0
dap_count: dw 0
    dw 0, BUFFER >> 4
dap_lba: dq 0

align 4, db 0
boot_info:
    dd 0, 0, 0                 ; Version, module physical base, exact byte size.
stage2_map_count: dw 0
stage2_map_failed: db 0
    db 0
stage2_map: times E820_ENTRY_SIZE * E820_MAX_ENTRIES db 0

align 8, db 0
gdt:
    dq 0
    dq 0x00CF9A000000FFFF      ; Flat 32-bit code, 4 GiB.
    dq 0x00CF92000000FFFF      ; Flat 32-bit data, 4 GiB.
    dq 0x00009A000000FFFF      ; Byte-granularity 16-bit code, 64 KiB.
    dq 0x000092000000FFFF      ; Byte-granularity 16-bit data, 64 KiB.
gdtr:
    dw $ - gdt - 1
    dd gdt
