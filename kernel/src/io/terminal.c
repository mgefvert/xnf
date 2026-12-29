/*
 * Line-oriented input and VGA output for the standard console descriptors.
 * A kernel worker owns the edit buffer. The completed queue uses IRQ
 * exclusion so checking a line and parking a reader are atomic.
 */
#include "terminal.h"
#include "conio.h"
#include "irq.h"
#include "keyboard.h"
#include "preempt.h"
#include "scheduler.h"

enum {
    TERMINAL_LINE_BYTES = 64,   /* Includes the terminating newline. */
    TERMINAL_QUEUE_LINES = 4
};

typedef struct TerminalLine {
    uint8_t bytes[TERMINAL_LINE_BYTES];
    uint32_t length;
} TerminalLine;

typedef struct TerminalRead {
    uint8_t *bytes;
    uint32_t capacity;
    uint32_t count;
} TerminalRead;

static uint8_t edit[TERMINAL_LINE_BYTES - 1];
static uint32_t edit_length;
static TerminalLine lines[TERMINAL_QUEUE_LINES];
static uint32_t first_line, line_offset, terminal_line_count;
static WaitQueue terminal_read_wait_queue;
static bool input_started;

uint32_t terminal_write(const uint8_t *bytes, uint32_t size)
{
    preempt_disable();
    for (uint32_t i = 0; i < size; ++i)
        kputc(bytes[i]);
    preempt_enable();
    return size;
}

static void commit_line(void)
{
    /* Echo Enter before a reader can print a response to the line. */
    kputc('\n');
    uint32_t flags = irq_save();
    if (terminal_line_count < TERMINAL_QUEUE_LINES) {
        TerminalLine *line = &lines[(first_line + terminal_line_count) % TERMINAL_QUEUE_LINES];
        for (uint32_t i = 0; i < edit_length; ++i)
            line->bytes[i] = edit[i];
        line->bytes[edit_length] = '\n';
        line->length = edit_length + 1u;
        ++terminal_line_count;
        wait_queue_wake_one(&terminal_read_wait_queue);
    }
    irq_restore(flags);
    /* A full queue keeps its oldest lines and drops this new one. */
    edit_length = 0;
}

static void input_worker(void)
{
    uint8_t byte;
    while (keyboard_read(&byte, 1)) {
        if (byte == '\n') {
            commit_line();
        } else if (byte == '\b') {
            if (edit_length) {
                --edit_length;
                kputc('\b');
            }
        } else if (byte >= ' ' && byte <= '~' && edit_length < sizeof(edit)) {
            edit[edit_length++] = byte;
            kputc(byte);
        }
    }
}

bool terminal_start(void)
{
    if (!keyboard_is_ready())
        return true;
    preempt_disable();
    if (!input_started)
        input_started = scheduler_create(input_worker);
    bool started = input_started;
    preempt_enable();
    return started;
}

static bool line_ready(void *context)
{
    if (!terminal_line_count)
        return false;

    TerminalRead *read = context;
    const TerminalLine *line = &lines[first_line];
    uint32_t remaining = line->length - line_offset;
    read->count = remaining < read->capacity ? remaining : read->capacity;
    for (uint32_t i = 0; i < read->count; ++i)
        read->bytes[i] = line->bytes[line_offset + i];
    line_offset += read->count;
    if (line_offset == line->length) {
        line_offset = 0;
        first_line = (first_line + 1u) % TERMINAL_QUEUE_LINES;
        --terminal_line_count;
    }
    if (terminal_line_count)
        wait_queue_wake_one(&terminal_read_wait_queue);
    return true;
}

uint32_t terminal_read(uint8_t *bytes, uint32_t capacity)
{
    TerminalRead read = {bytes, capacity, 0};
    if (input_started && capacity)
        wait_queue_wait(&terminal_read_wait_queue, line_ready, &read);
    return read.count;
}
