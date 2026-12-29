/* Static PE32 layout. Keeping sections on distinct pages preserves permissions. */
ENTRY(_user_start)
SECTIONS
{
    .text USER_IMAGE_BASE + 0x1000 : { *(.text*) }
    .rdata ALIGN(0x1000) : { *(.rdata*) *(.rodata*) }
    .data ALIGN(0x1000) : { *(.data*) }
    .bss ALIGN(0x1000) : { *(.bss*) *(COMMON) }
}
