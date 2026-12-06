/*
 * Receive translated PS/2 set-1 scancodes on IRQ1 and decode them in a reader.
 * The ring and decoder share the wait queue's single-CPU IRQ exclusion.
 */
#include "keyboard.h"
#include "scheduler.h"

enum {
    PS2_DATA = 0x60,
    PS2_STATUS = 0x64,
    PS2_COMMAND = 0x64,
    OUTPUT_FULL = 0x01,
    INPUT_FULL = 0x02,
    AUX_OUTPUT = 0x20,
    OUTPUT_ERROR = 0xc0,
    CONFIG_IRQ1 = 0x01,
    CONFIG_CLOCK_DISABLED = 0x10,
    CONFIG_TRANSLATE = 0x40,
    PS2_ACK = 0xfa,
    POLL_LIMIT = 100000,
    KEYBOARD_CAPACITY = 64
};

static uint8_t scancodes[KEYBOARD_CAPACITY];
static uint32_t read_index, keyboard_count;
static WaitQueue keyboard_wait_queue;
static bool ready, extended, caps_lock;
static uint8_t shift_keys, pause_bytes;

extern void interrupts_unmask_keyboard(void);

static inline uint8_t inb(uint16_t port)
{
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a" (value) : "Nd" (port));
    return value;
}

static inline void outb(uint16_t port, uint8_t value)
{
    __asm__ volatile ("outb %0, %1" : : "a" (value), "Nd" (port));
}

static bool send_byte(uint16_t port, uint8_t value)
{
    for (uint32_t i = 0; i < POLL_LIMIT; ++i) {
        if (!(inb(PS2_STATUS) & INPUT_FULL)) {
            outb(port, value);
            return true;
        }
    }
    return false;
}

static bool receive_byte(uint8_t *value)
{
    for (uint32_t i = 0; i < POLL_LIMIT; ++i) {
        uint8_t status = inb(PS2_STATUS);
        if (status & OUTPUT_FULL) {
            uint8_t byte = inb(PS2_DATA);
            if (!(status & (AUX_OUTPUT | OUTPUT_ERROR))) {
                *value = byte;
                return true;
            }
        }
    }
    return false;
}

static bool configure(uint8_t config)
{
    return send_byte(PS2_COMMAND, 0x60) && send_byte(PS2_DATA, config);
}

static bool keyboard_command(uint8_t command)
{
    uint8_t reply;
    return send_byte(PS2_DATA, command) && receive_byte(&reply) && reply == PS2_ACK;
}

bool keyboard_init(void)
{
    /* Disable the first clock and discard firmware input before requesting
       the controller configuration byte. Keep IRQ1 masked during replies. */
    if (!send_byte(PS2_COMMAND, 0xad))
        return false;
    for (uint32_t i = 0; i < POLL_LIMIT && (inb(PS2_STATUS) & OUTPUT_FULL); ++i)
        (void)inb(PS2_DATA);

    uint8_t config;
    if (!send_byte(PS2_COMMAND, 0x20) || !receive_byte(&config))
        return false;
    config = (uint8_t)((config | CONFIG_TRANSLATE) & ~(CONFIG_IRQ1 | CONFIG_CLOCK_DISABLED));
    /* Enable the first port, select device set 2, and use controller
       translation to receive set 1. F5/F4 bracket setup with scanning off/on. */
    if (!configure(config) || !send_byte(PS2_COMMAND, 0xae) ||
        !keyboard_command(0xf5) || !keyboard_command(0xf0) ||
        !keyboard_command(0x02) || !keyboard_command(0xf4) ||
        !configure((uint8_t)(config | CONFIG_IRQ1)))
        return false;

    ready = true;
    interrupts_unmask_keyboard();
    return true;
}

void keyboard_irq(void)
{
    /* A chord can put several bytes in the controller before IRQ1 runs.
       Drain the burst before returning to the edge-triggered PIC. */
    for (uint32_t i = 0; i < KEYBOARD_CAPACITY; ++i) {
        uint8_t status = inb(PS2_STATUS);
        if (!(status & OUTPUT_FULL))
            break;
        uint8_t scan = inb(PS2_DATA);
        if (status & (AUX_OUTPUT | OUTPUT_ERROR) || keyboard_count == KEYBOARD_CAPACITY)
            continue;
        scancodes[(read_index + keyboard_count) % KEYBOARD_CAPACITY] = scan;
        ++keyboard_count;
        wait_queue_wake_one(&keyboard_wait_queue);
    }
}

bool keyboard_is_ready(void)
{
    return ready;
}

/* Index tables by set-1 make code. The shifted table only overrides
   punctuation and digits. Letters use Shift XOR Caps Lock. */
static const uint8_t unshifted[0x3a] = {
    [0x02] = '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=',
    [0x0e] = '\b', [0x10] = 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']',
    [0x1c] = '\n', [0x1e] = 'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`',
    [0x2b] = '\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', [0x39] = ' '
};

static const uint8_t shifted[0x3a] = {
    [0x02] = '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+',
    [0x1a] = '{', '}', [0x27] = ':', '"', '~', [0x2b] = '|', [0x33] = '<', '>', '?'
};

static uint8_t decode(uint8_t scan)
{
    if (pause_bytes) {
        --pause_bytes;
        return 0;
    }
    if (scan == 0xe1) {
        pause_bytes = 5;
        extended = false;
        return 0;
    }
    if (scan == 0xe0) {
        extended = true;
        return 0;
    }
    if (extended) {
        extended = false;
        return scan == 0x1c ? '\n' : 0; /* Keypad Enter. */
    }

    uint8_t code = scan & 0x7f;
    bool release = (scan & 0x80) != 0;
    if (code == 0x2a || code == 0x36) {
        uint8_t bit = code == 0x2a ? 1u : 2u;
        shift_keys = release ? (uint8_t)(shift_keys & ~bit) : (uint8_t)(shift_keys | bit);
        return 0;
    }
    if (code == 0x3a && !release)
        caps_lock = !caps_lock;
    if (release || code >= sizeof(unshifted))
        return 0;
    uint8_t byte = unshifted[code];
    if (byte >= 'a' && byte <= 'z')
        return (shift_keys != 0) != caps_lock ? (uint8_t)(byte - 'a' + 'A') : byte;
    return shift_keys && shifted[code] ? shifted[code] : byte;
}

typedef struct KeyboardRead {
    uint8_t *bytes;
    uint32_t capacity;
    uint32_t count;
} KeyboardRead;

static bool read_ready(void *context)
{
    KeyboardRead *read = context;
    while (keyboard_count && read->count < read->capacity) {
        uint8_t scan = scancodes[read_index];
        read_index = (read_index + 1u) % KEYBOARD_CAPACITY;
        --keyboard_count;
        uint8_t byte = decode(scan);
        if (byte)
            read->bytes[read->count++] = byte;
    }
    return read->count != 0;
}

uint32_t keyboard_read(uint8_t *bytes, uint32_t capacity)
{
    KeyboardRead read = {bytes, capacity, 0};
    if (!ready || !capacity || !wait_queue_wait(&keyboard_wait_queue, read_ready, &read))
        return 0;
    return read.count;
}
