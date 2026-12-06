# XNF console and hardware I/O

[src/conio.c](../src/conio.c) provides VGA output, and
[src/keyboard.c](../src/keyboard.c) provides PS/2 keyboard input.

## Text memory and color

The console assumes an 80-column, 25-row VGA color text screen at physical
`0xB8000`. Each cell is a 16-bit word: the low byte is the character and the
high byte is its attribute. A write forms `character | (attribute << 8)`.
The pointer is volatile because stores affect hardware even when C never
reads the stored value back.

Attribute bits 0..3 select foreground color and bits 4..6 select background.
Bit 7 depends on the existing VGA blink/background-intensity configuration;
XNF does not change that configuration. The default attribute is `0x07`.
`ksetcolor()` affects subsequent output; it does not recolor previous cells.
`clear_screen()` fills every cell with a space in the current attribute.

VGA memory remains identity-mapped in the permanent bootstrap prefix. It is
device memory, not PMM-managed RAM. Port I/O is a separate mechanism: `IN` and
`OUT` address hardware ports and do not need virtual mappings for those ports.

## Cursor and scrolling

The software cursor is a linear cell index, `row * 80 + column`. Division and
remainder recover coordinates. `ksetcursor(column, row)` clamps to the screen;
`kgetcursor(&column, &row)` requires two writable output pointers.

The hardware cursor is mirrored through the CRTC's index/data ports:

| Port/register | Purpose |
| --- | --- |
| `0x3D4` | Select a CRTC register |
| `0x3D5` | Read/write the selected register |
| Register `0x0A`, bit 5 | Cursor disable; cleared without changing cursor shape |
| Register `0x0F` | Low byte of cursor cell index |
| Register `0x0E` | High byte of cursor cell index |

Output wraps at the screen edge. When advancing beyond the last row, the
console copies rows upward, clears the final row, and leaves the cursor there.
Forward copying is safe because the destination lies below the source in
memory. Newline starts the next row; carriage return starts the current row;
backspace moves back and erases when a previous cell exists.

## Output API and formatting

All public functions use the kernel's [cdecl ABI](BOOT.md#linker-layout-and-c-interface).

| Function | Behavior |
| --- | --- |
| `kputc`, `kputs` | Output one character or a null-terminated string |
| `clear_screen` | Fill screen with spaces and reset cursor |
| `ksetcolor`, `kgetcolor` | Set/read the current attribute |
| `ksetcursor`, `kgetcursor` | Set/read cell coordinates |
| `kprint_hex` | `0x` plus eight uppercase hexadecimal digits |
| `kprint_hex64` | `0x` plus sixteen uppercase hexadecimal digits |
| `kprint_dec` | Unsigned 32-bit decimal |

The small `kprintf()` supports the following conversions; widths, precision,
length modifiers, and floating point are not implemented:

| Conversion | Argument and output |
| --- | --- |
| `%s` | Null-terminated string pointer |
| `%c` | Character promoted to `int` by C's variadic rules |
| `%d` | Signed `int` decimal |
| `%x` | Unsigned 32-bit value using `kprint_hex` formatting |
| `%X` | XNF extension: unsigned 64-bit value using `kprint_hex64` |
| `%%` | Literal percent sign, no argument |

`%X` differs from standard printf and consumes a different argument size than
`%x`; callers must pass the correct type. Hex printing extracts four-bit
nibbles, and the 64-bit printer prints two halves without runtime division
helpers. Decimal conversion collects remainders in reverse, then prints them
backward. Signed conversion computes magnitude with unsigned subtraction so
`INT_MIN` does not cause signed-negation overflow.

## User console output

`int 0x80` with EAX set to 1 writes a counted buffer. EBX holds the user
address and ECX holds the length, up to 256 bytes. The kernel verifies the
entire range before writing to VGA, including every page a buffer crosses.
EAX returns the number of bytes written, `-14` for an invalid address, or
`-22` for an oversized request. A zero-length request returns zero without
reading EBX. Output uses the same cursor and scrolling behavior as `kputc`.

## Keyboard input

Boot configures the first PS/2 port to accept device set 2 and translate it to
set 1. IRQ1 drains pending scancodes into a 64-byte ring and wakes readers
through the scheduler's wait queue. The driver discards bytes beyond the
ring's capacity. The reader decodes keys under the wait queue's IRQ
exclusion, so the empty check and sleep cannot miss an arriving key.
The decoder provides US ASCII, Shift, Caps Lock, Enter, and Backspace.

`int 0x80` with EAX set to 3 reads into the writable user buffer in EBX.
ECX holds the capacity, up to 256 bytes. The kernel validates the full
buffer before waiting. A nonempty read blocks until it can return at least
one decoded byte and may return fewer bytes than requested. EAX returns
the count, `-14` for an invalid buffer, `-22` for excess capacity, or
`-19` if the keyboard is unavailable. A zero-length read returns zero
immediately. The user program handles echo, Backspace, and line collection.

## Execution context and failures

Each public console call excludes thread switches for its complete operation;
nested formatting calls use the same guard. Separate calls can interleave,
including a color change followed by output. IRQ handlers must not use the
console; preemption guards do not exclude interrupt-side interleaving.
Fatal exceptions and panics can interrupt console work; their terminal output
uses the nestable guard rather than waiting on a lock held by the interrupted
thread. A fatal report may follow partially written output and never resumes it.

`kernel_panic(subsystem, reason)` disables IRQs, prints through the initialized
console, and halts permanently. Pre-.bss boot failure must instead use the
raw VGA path because console cursor state is not initialized yet. QEMU tests
read VGA cells as physical memory, so these diagnostics are observable even
without a visible emulator window. See [validation](BUILD.md#validation).
