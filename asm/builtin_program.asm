; -----------------------------------------------------------------------------
; Embed the linked user image as kernel data and expose its ProcessImage.
; Internal program addresses still refer to the user address at which it was linked.
; -----------------------------------------------------------------------------

bits 32
global _builtin_hello_image

section .rodata align=4

; ProcessImage fields in inc/process_image.h, in 32-bit C layout order.
_builtin_hello_image:
    dd USER_IMAGE_BASE          ; Entry address, checked by the user linker.
    dd USER_IMAGE_BASE          ; Destination of the read-only text segment.
    dd hello_bytes              ; Kernel source address for loading the image.
    dd hello_end - hello_bytes  ; Exact byte count before any mapping alignment.

hello_bytes:
    incbin "user_hello.bin"
hello_end:
