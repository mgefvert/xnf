/* Resolve drive names through the Object Manager and pin mounted volumes on open. */
#include <limits.h>
#include "volume.h"
#include "fat32.h"
#include "system_volume.h"

#include "boot_info.h"
#include "panic.h"
#include "preempt.h"
#include "vmm.h"

typedef struct MountedVolume {
    Fat32 fat;
    const void *owned_pages;
    bool system;
} MountedVolume;

static void volume_destroy(void *body)
{
    MountedVolume *volume = body;
    if (volume->owned_pages && !vmm_free_pages((void *)volume->owned_pages))
        kernel_panic("Volume", "lost boot module mapping");
}

static const ObjectType volume_type = {"Mounted volume", sizeof(MountedVolume), volume_destroy};

enum { VOLUME_PREFIX = sizeof("/volume/") - 1 };
_Static_assert(XNF_VOLUME_NAME_MAX + VOLUME_PREFIX == OBJECT_NAME_MAX, "volume name ABI");

static bool volume_key(StringView drive, char key[OBJECT_NAME_MAX])
{
    if (!drive.length || drive.length > OBJECT_NAME_MAX - VOLUME_PREFIX)
        return false;
    kmemcpy_checked(key, OBJECT_NAME_MAX, "/volume/", VOLUME_PREFIX);
    for (uint32_t i = 0; i < drive.length; ++i) {
        char c = drive.data[i];
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
        if ((c < 'a' || c > 'z') && (c < '0' || c > '9') && c != '_' && c != '-')
            return false;
        key[VOLUME_PREFIX + i] = c;
    }
    return true;
}

static int mount(StringView name, MountedVolume *volume)
{
    Object *object;
    if (object_create(&volume_type, &object) != OBJECT_OK) {
        volume_destroy(volume);
        return FILE_NO_MEMORY;
    }
    MountedVolume *body = object_body(object, &volume_type);
    *body = *volume;
    ObjectResult result = object_publish(name, object);
    object_release(object);
    if (result == OBJECT_NAME_EXISTS)
        return FILE_EXISTS;
    return result == OBJECT_OK ? 0 : FILE_NO_MEMORY;
}

int volume_mount_fat32(StringView drive, const uint8_t *bytes, uint32_t size)
{
    char key[OBJECT_NAME_MAX];
    if (!volume_key(drive, key))
        return FILE_INVALID;
    RamDisk disk;
    MountedVolume volume = {0};
    if (!bytes || !ramdisk_init(&disk, bytes, size) || !fat32_mount(&volume.fat, &disk))
        return FILE_IO_ERROR;
    return mount(string_view(key, VOLUME_PREFIX + drive.length), &volume);
}

bool system_volume_mount(void)
{
    MountedVolume volume = {.system = true};
    return mount(STRING_VIEW_LITERAL("/volume/sys"), &volume) == 0;
}

int volume_read_name(uint32_t index, XnfVolumeEntry *entry)
{
    char key[OBJECT_NAME_MAX + 1];
    if (!object_name_at(&volume_type, index, key, sizeof(key)))
        return 0;
    *entry = (XnfVolumeEntry){0};
    kstr_copy(entry->name, sizeof(entry->name), string_view_cstr(key + VOLUME_PREFIX));
    return 1;
}

bool boot_volume_mount(void)
{
    preempt_disable();
    bool mounted = false;
    uint32_t size = boot_module_size;
    if (size) {
        uint32_t pages = (uint32_t)(((uint64_t)size + PAGE_SIZE - 1u) / PAGE_SIZE);
        const void *mapping = vmm_adopt_pages(boot_module_base, pages);
        if (mapping) {
            /* Ownership has moved to VMM. A remount needs a new payload. */
            boot_module_size = 0;
            boot_module_base = 0;
            RamDisk disk;
            MountedVolume volume = {.owned_pages = mapping};
            if (ramdisk_init(&disk, mapping, size) && fat32_mount(&volume.fat, &disk))
                mounted = mount(STRING_VIEW_LITERAL("/volume/boot"), &volume) == 0;
            else
                volume_destroy(&volume);
        }
    }
    preempt_enable();
    return mounted;
}

int volume_unmount(StringView drive)
{
    char key[OBJECT_NAME_MAX];
    if (!volume_key(drive, key))
        return FILE_INVALID;
    StringView name = string_view(key, VOLUME_PREFIX + drive.length);
    Object *object;
    ObjectResult result = object_lookup(name, &volume_type, &object);
    if (result != OBJECT_OK)
        return result == OBJECT_REFERENCE_LIMIT ? FILE_NO_MEMORY : FILE_NO_DEVICE;
    result = object_unpublish(name, object);
    object_release(object);
    return result == OBJECT_OK ? 0 : FILE_NO_DEVICE;
}

static int resolve_volume(StringView path, Object **object, StringView *relative)
{
    if (path.length > FILE_PATH_MAX)
        return FILE_INVALID;

    uint32_t i = 0;
    while (i < path.length && path.data[i] != ':')
        ++i;
    if (!i || i == path.length)
        return FILE_INVALID;
    uint32_t start = i + 1;
    if (start < path.length) {
        if (path.data[start] != '\\' && path.data[start] != '/')
            return FILE_INVALID;
        ++start;
    }

    char key[OBJECT_NAME_MAX];
    if (!volume_key(string_view(path.data, i), key))
        return FILE_INVALID;
    ObjectResult lookup = object_lookup(string_view(key, VOLUME_PREFIX + i), &volume_type, object);
    if (lookup != OBJECT_OK)
        return lookup == OBJECT_REFERENCE_LIMIT ? FILE_NO_MEMORY : FILE_NO_DEVICE;

    *relative = string_view(path.data + start, path.length - start);
    return 0;
}

int volume_open(StringView path, VolumeFile *file)
{
    VolumeFile opened = {0};
    StringView relative;
    int result = resolve_volume(path, &opened.volume, &relative);
    if (result < 0)
        return result;
    const MountedVolume *volume = object_body(opened.volume, &volume_type);
    if (volume->system)
        result = system_file_open(relative, &opened);
    else {
        result = fat32_open(&volume->fat, relative, &opened.cluster, &opened.size);
        opened.first_cluster = opened.cluster;
    }
    if (result < 0) {
        object_release(opened.volume);
        return result;
    }
    *file = opened;
    return 0;
}

int volume_opendir(StringView path, VolumeDirectory *directory)
{
    VolumeDirectory opened;
    StringView relative;
    int result = resolve_volume(path, &opened.volume, &relative);
    if (result < 0)
        return result;
    const MountedVolume *volume = object_body(opened.volume, &volume_type);
    result = volume->system ? system_dir_open(relative, &opened) :
             fat32_opendir(&volume->fat, relative, &opened.cursor);
    if (result < 0) {
        object_release(opened.volume);
        return result;
    }
    *directory = opened;
    return 0;
}

int volume_readdir(VolumeDirectory *directory, XnfDirEntry *entry)
{
    const MountedVolume *volume = object_body(directory->volume, &volume_type);
    return volume->system ? system_dir_read(directory, entry) :
           fat32_readdir(&volume->fat, &directory->cursor, entry);
}

int volume_read(VolumeFile *file, uint8_t *buffer, uint32_t size)
{
    if (file->offset >= file->size)
        return 0;
    uint32_t remaining = file->size - file->offset;
    if (size > remaining)
        size = remaining;
    if (size > INT_MAX)
        size = INT_MAX;
    if (!size)
        return 0;
    const MountedVolume *volume = object_body(file->volume, &volume_type);
    if (volume->system) {
        kmemcpy_checked(buffer, size, file->snapshot + file->offset, size);
        file->offset += size;
        return (int)size;
    }
    int count = fat32_read(&volume->fat, &file->cluster,
                           file->offset, buffer, size);
    if (count > 0)
        file->offset += (uint32_t)count;
    return count;
}

int volume_seek(VolumeFile *file, int offset, uint32_t origin)
{
    long long position = offset;
    if (origin == XNF_SEEK_CUR)
        position += file->offset;
    else if (origin == XNF_SEEK_END)
        position += file->size;
    else if (origin != XNF_SEEK_SET)
        return FILE_INVALID;
    if (position < 0)
        return FILE_INVALID;
    if (position > INT_MAX)
        return FILE_OVERFLOW;

    uint32_t next = (uint32_t)position;
    const MountedVolume *volume = object_body(file->volume, &volume_type);
    if (volume->system) {
        file->offset = next;
        return (int)next;
    }
    uint32_t cluster = file->first_cluster;
    /* At a cluster boundary read() advances from the preceding cluster. */
    if (next && next < file->size) {
        int result = fat32_cluster_at(&volume->fat, cluster, next - 1);
        if (result < 0)
            return result;
        cluster = (uint32_t)result;
    }
    file->offset = next;
    file->cluster = cluster;
    return (int)next;
}
