/*
 * Place the flat kernel at its BIOS load address and expose reservation bounds.
 * Loaded sections, zeroed .bss, and the uninitialized stack have distinct lifetimes.
 */

SECTIONS
{
    /* The BIOS loads the first kernel byte at physical 0x10000. */
    . = 0x10000;
    __kernel_start = .;

    .boot :
    {
        KEEP(*(.boot))
    }
    /* The real-mode entry, BIOS data and temporary stack use 16-bit offsets. */
    ASSERT(SIZEOF(.boot) < 0x10000, "kernel entry exceeds its real-mode segment")

    .text :
    {
        *(.text)
        *(.text.*)
        *(.text$*)
    }

    .rodata :
    {
        *(.rodata)
        *(.rodata.*)
        *(.rdata)
        *(.rdata.*)
        *(.rdata$*)
    }

    .data :
    {
        *(.data)
        *(.data.*)
        *(.data$*)
    }

    .bss (NOLOAD) :
    {
        /* NOLOAD gives globals RAM addresses without inflating the flat disk
           image. Assembly uses these bounds to supply C's zero-init guarantee. */
        . = ALIGN(4);
        __bss_start = .;
        *(.bss)
        *(.bss.*)
        *(.bss$*)
        *(COMMON)
        . = ALIGN(4);
        __bss_end = .;
    }

    /* Reserve a page-aligned 16 KiB stack after .bss; the x86 stack grows down. */
    . = ALIGN(4096);
    .stack (NOLOAD) :
    {
        __kernel_stack_bottom = .;
        . += 16K;
        __kernel_stack_top = .;
    }

    /* Exclusive end includes the entire reserved bootstrap stack. */
    __kernel_end = .;
    ASSERT(__kernel_end <= 0xA0000, "kernel extent overlaps VGA/firmware aperture")

    /DISCARD/ :
    {
        /* Runtime unwinding, build notes, and PE linker directives have no
           consumer in this bare-metal image and must not leak into the disk. */
        *(.comment)
        *(.note*)
        *(.eh_frame*)
        *(.drectve)
    }
}
