/* Map the BIOS loader below 64 KiB for real-mode addressing. */
SECTIONS
{
    . = 0x8000;
    .loader : {
        *(.loader)
        *(.text*)
        *(.rdata*)
        *(.rodata*)
        *(.data*)
    }
    ASSERT(. <= 0x9E00, "stage 2 overlaps its disk manifest")
    /DISCARD/ : { *(.bss*) *(.eh_frame*) *(.drectve) *(.comment) *(.note*) }
}
