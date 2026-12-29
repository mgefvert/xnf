/* Load fixed-base PE32 images built for the XNF syscall ABI. */
#include <stddef.h>
#include "process_internal.h"
#include "kheap.h"
#include "paging_internal.h"

enum {
    PE_COFF_BYTES = 24,
    PE_OPTIONAL_BYTES = 96,
    PE_SECTION_BYTES = 40,
    PE_MAX_SECTIONS = 16,
    PE_FILE_MAX = 1024 * 1024,
    PE_MACHINE_I386 = 0x014c,
    PE32_MAGIC = 0x010b,
    PE_NATIVE = 1,
    PE_EXECUTABLE = 0x0002,
    PE_DLL = 0x2000
};

#define PE_SECTION_EXECUTE 0x20000000u
#define PE_SECTION_READ    0x40000000u
#define PE_SECTION_WRITE   0x80000000u

static uint32_t word(const uint8_t *bytes)
{
    return bytes[0] | (uint32_t)bytes[1] << 8;
}

static uint32_t dword(const uint8_t *bytes)
{
    return word(bytes) | word(bytes + 2) << 16;
}

static int load_pe(const uint8_t *bytes, uint32_t size, ProcessCompletion *completion)
{
    if (size < 64 || word(bytes) != 0x5a4d)
        return -XNF_ENOEXEC;
    uint32_t pe = dword(bytes + 0x3c);
    if (pe < 64 || pe > size || size - pe < PE_COFF_BYTES)
        return -XNF_ENOEXEC;
    const uint8_t *header = bytes + pe;
    uint32_t count = word(header + 6), optional_size = word(header + 20);
    uint32_t characteristics = word(header + 22);
    uint32_t after_coff = size - pe - PE_COFF_BYTES;
    if (dword(header) != 0x00004550 || word(header + 4) != PE_MACHINE_I386 ||
        !(characteristics & PE_EXECUTABLE) || (characteristics & PE_DLL) ||
        !count || count > PE_MAX_SECTIONS || optional_size < PE_OPTIONAL_BYTES ||
        optional_size > after_coff || count > (after_coff - optional_size) / PE_SECTION_BYTES)
        return -XNF_ENOEXEC;

    const uint8_t *optional = header + PE_COFF_BYTES;
    uint32_t entry = dword(optional + 16), base = dword(optional + 28);
    uint32_t image_size = dword(optional + 56), headers = dword(optional + 60);
    uint32_t directories = dword(optional + 92);
    if (word(optional) != PE32_MAGIC || word(optional + 68) != PE_NATIVE || base != KERNEL_VIRTUAL_END ||
        dword(optional + 32) != PAGE_SIZE || image_size > PAGING_TABLE_SPAN ||
        entry >= image_size || headers > size ||
        headers < pe + PE_COFF_BYTES + optional_size + count * PE_SECTION_BYTES ||
        directories > (optional_size - PE_OPTIONAL_BYTES) / 8)
        return -XNF_ENOEXEC;

    /* Imports, relocations, TLS and other PE directories have no XNF ABI. */
    for (uint32_t i = 0; i < directories; ++i) {
        const uint8_t *directory = optional + PE_OPTIONAL_BYTES + 8 * i;
        if (dword(directory) || dword(directory + 4))
            return -XNF_ENOEXEC;
    }

    ProcessSegment segments[PE_MAX_SECTIONS];
    bool executable_entry = false;
    const uint8_t *section = optional + optional_size;
    for (uint32_t i = 0; i < count; ++i, section += PE_SECTION_BYTES) {
        uint32_t memory = dword(section + 8), rva = dword(section + 12);
        uint32_t raw = dword(section + 16), offset = dword(section + 20);
        uint32_t flags = dword(section + 36);
        if (!memory || rva < headers || rva >= image_size || memory > image_size - rva ||
            (raw && (offset < headers || offset > size || raw > size - offset)) ||
            !(flags & PE_SECTION_READ) ||
            ((flags & PE_SECTION_EXECUTE) && (flags & PE_SECTION_WRITE)))
            return -XNF_ENOEXEC;
        /* Raw data may include file-alignment padding beyond VirtualSize. */
        uint32_t copy = raw < memory ? raw : memory;
        segments[i] = (ProcessSegment){base + rva, copy ? bytes + offset : 0,
                                       copy, memory, (flags & PE_SECTION_WRITE) != 0};
        if ((flags & PE_SECTION_EXECUTE) && entry >= rva && entry - rva < copy)
            executable_entry = true;
    }
    ProcessLoadImage image = {base + entry, segments, count};
    if (!executable_entry)
        return -XNF_ENOEXEC;
    return process_start_image(&image, completion) ? 0 : -XNF_ENOMEM;
}

static int start_path(StringView path, ProcessCompletion *completion)
{
    VolumeFile file;
    int result = volume_open(path, &file);
    if (result < 0)
        return result;
    result = -XNF_ENOEXEC;
    if (file.size && file.size <= PE_FILE_MAX) {
        uint8_t *bytes = kmalloc(file.size);
        if (bytes) {
            result = volume_read(&file, bytes, file.size) == (int)file.size
                     ? load_pe(bytes, file.size, completion) : -XNF_EIO;
            kfree(bytes);
        } else {
            result = -XNF_ENOMEM;
        }
    }
    object_release(file.volume);
    return result;
}

bool start_process_from_path(StringView path)
{
    return start_path(path, NULL) == 0;
}

int process_run_from_path(StringView path)
{
    ProcessCompletion completion = {0};
    int result = start_path(path, &completion);
    return result < 0 ? result : process_wait_completion(&completion);
}
