/* Mount the production payload, run the file probe, then verify ownership. */
#include "boot_info.h"
#include "clock.h"
#include "kheap.h"
#include "kernel_test.h"
#include "mm.h"
#include "panic.h"
#include "pmm.h"
#include "process.h"
#include "scheduler.h"
#include "vmm.h"

extern const uint8_t user_fileio_start[], user_fileio_end[];
extern volatile uint32_t timer_ticks;
volatile uint32_t fileio_test_done;
uint8_t *fileio_test_payload;
uint32_t fileio_test_payload_size;
static uint32_t physical_before_fixture, virtual_before_fixture;

void fileio_test_prepare(void)
{
    extern void interrupts_enable_and_halt(void);
    physical_before_fixture = pmm_free_pages();
    virtual_before_fixture = vmm_free_page_count();
    if (!fileio_test_payload_size || fileio_test_payload_size > 16384)
        kernel_panic("File I/O test", "invalid fixture size");
    fileio_test_payload = vmm_alloc_pages((fileio_test_payload_size + PAGE_SIZE - 1) / PAGE_SIZE);
    if (!fileio_test_payload)
        kernel_panic("File I/O test", "fixture allocation failed");
    /* QEMU loads the fixture into this mapped buffer before starting the test. */
    for (;;) interrupts_enable_and_halt();
}

static void check_cluster_chains(void)
{
    VolumeFile file;
    if (volume_mount_fat32(STRING_VIEW_LITERAL("ram"), fileio_test_payload, fileio_test_payload_size) ||
        volume_open(STRING_VIEW_LITERAL("ram:\\docs\\bad.txt"), &file) != FILE_IO_ERROR ||
        volume_open(STRING_VIEW_LITERAL("RAM:\\DOCS\\CHAIN.TXT"), &file))
        kernel_panic("File I/O test", "chain lookup failed");

    uint8_t bytes[512];
    if (volume_read(&file, bytes, 510) != 510 || bytes[509] != 'A' ||
        volume_read(&file, bytes, 6) != 6 || kmemcmp(bytes, "AABBBB", 6) ||
        volume_read(&file, bytes, sizeof(bytes)) != 509 || bytes[507] != 'B' || bytes[508] != 'C' ||
        volume_read(&file, bytes, 1) != 0)
        kernel_panic("File I/O test", "fragmented read failed");
    object_release(file.volume);
    uint32_t allocations = kheap_live_allocations();
    uint32_t physical = pmm_free_pages();
    uint32_t virtual_pages = vmm_free_page_count();
    if (start_process_from_path(STRING_VIEW_LITERAL("ram:\\overlap.x")) ||
        start_process_from_path(STRING_VIEW_LITERAL("ram:\\badraw.x")) ||
        start_process_from_path(STRING_VIEW_LITERAL("boot:\\readme.txt")) ||
        kheap_live_allocations() != allocations || pmm_free_pages() != physical ||
        vmm_free_page_count() != virtual_pages)
        kernel_panic("File I/O test", "invalid executable accepted or leaked");
    if (volume_unmount(STRING_VIEW_LITERAL("ram")))
        kernel_panic("File I/O test", "fixture unmount failed");
}

static void check_clock_snapshot(void)
{
    VolumeFile file;
    if (!system_volume_mount() || volume_open(STRING_VIEW_LITERAL("SYS:/CLOCK/USEC"), &file))
        kernel_panic("File I/O test", "clock open failed");
    uint8_t snapshot[sizeof(file.snapshot)];
    uint64_t before = clock_monotonic_us();
    if (volume_read(&file, snapshot, 2) != 2 || !scheduler_sleep(3) ||
        clock_monotonic_us() <= before ||
        volume_read(&file, snapshot + 2, sizeof(snapshot) - 2) != (int)file.size - 2 ||
        volume_read(&file, snapshot, 1) != 0 || volume_seek(&file, 0, XNF_SEEK_SET) != 0)
        kernel_panic("File I/O test", "clock snapshot cursor failed");
    uint8_t again[sizeof(snapshot)];
    if (volume_read(&file, again, sizeof(again)) != (int)file.size ||
        snapshot[file.size - 1] != '\n' || kmemcmp(snapshot, again, file.size))
        kernel_panic("File I/O test", "clock snapshot changed across reads");
    object_release(file.volume);
    if (volume_unmount(STRING_VIEW_LITERAL("sys")))
        kernel_panic("File I/O test", "sys unmount failed");
}

void fileio_test_start(void)
{
    uint32_t allocated = kheap_live_allocations();
    uint32_t module_pages = (boot_module_size + PAGE_SIZE - 1u) / PAGE_SIZE;
    __asm__ volatile ("sti" : : : "memory");
    if (!scheduler_start(0, 0) || !module_pages || !boot_volume_mount() || boot_volume_mount())
        kernel_panic("File I/O test", "startup failed");
    check_cluster_chains();
    check_clock_snapshot();

    uint32_t mounted = kheap_live_allocations();
    ProcessImage image = hello_test_image;
    image.text_bytes = user_fileio_start;
    image.text_size = (uint32_t)user_fileio_end - (uint32_t)user_fileio_start;
    if (!start_process(&image))
        kernel_panic("File I/O test", "process startup failed");

    uint32_t start = timer_ticks;
    /* Sleep so idle can reap the exited process and its still-open descriptor. */
    do {
        if (timer_ticks - start >= 100 || !scheduler_sleep(1))
            kernel_panic("File I/O test", "process cleanup timed out");
    } while (kheap_live_allocations() != mounted);

    VolumeFile pinned, reopened;
    VolumeDirectory directory;
    if (volume_open(STRING_VIEW_LITERAL("boot:\\readme.txt"), &pinned) ||
        volume_opendir(STRING_VIEW_LITERAL("boot:"), &directory) ||
        volume_unmount(STRING_VIEW_LITERAL("BOOT")) ||
        volume_open(STRING_VIEW_LITERAL("boot:\\readme.txt"), &reopened) != FILE_NO_DEVICE)
        kernel_panic("File I/O test", "drive removal failed");
    uint8_t byte;
    if (volume_read(&pinned, &byte, 1) != 1 || byte != 'W')
        kernel_panic("File I/O test", "unmounted volume lost open file");
    object_release(pinned.volume);
    XnfDirEntry entry;
    if (volume_readdir(&directory, &entry) != 1)
        kernel_panic("File I/O test", "unmounted volume lost open directory");
    object_release(directory.volume);
    if (!vmm_free_pages(fileio_test_payload) || kheap_live_allocations() != allocated ||
        pmm_free_pages() != physical_before_fixture + module_pages ||
        vmm_free_page_count() != virtual_before_fixture)
        kernel_panic("File I/O test", "resources leaked");
    fileio_test_done = 1;
    scheduler_finish_bootstrap();
}
