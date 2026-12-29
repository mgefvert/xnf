; Embed the generated sparse volume and expose its byte span to C.
bits 32
global _boot_volume_bytes, _boot_volume_size
section .rodata align=4
_boot_volume_size: dd volume_end - _boot_volume_bytes
_boot_volume_bytes: incbin "boot_volume.bin"
volume_end:
