/*
 * Place the flat kernel at its stage-2 load address and expose reservation bounds.
 * Loaded sections, zeroed .bss, and the uninitialized stack have distinct lifetimes.
 */

SECTIONS
{
    /* Stage 2 loads the first kernel byte at physical 1 MiB. */
    . = 0x100000;
    __kernel_start = .;

    .boot :
    {
        KEEP(*(.boot))
    }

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
    ASSERT(__kernel_end < 0x10000000, "kernel extent leaves no kernel virtual arena")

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
