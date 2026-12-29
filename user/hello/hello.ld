/*
 * Link the first user program at its execution address. Code and its message
 * share one read-only segment so the embedded image needs no page padding.
 */
ENTRY(_user_entry)

SECTIONS
{
    .text USER_IMAGE_BASE :
    {
        *(.text)
    }

    ASSERT(_user_entry == USER_IMAGE_BASE, "user entry must start the image")
}
