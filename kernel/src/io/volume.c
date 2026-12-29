/* Resolve drive names through the Object Manager and pin mounted volumes on open. */
#include <limits.h>
#include "volume.h"
#include "fat32.h"

extern const uint8_t boot_volume_bytes[];
extern const uint32_t boot_volume_size;

static const ObjectType volume_type = {"FAT32 volume", sizeof(Fat32), 0};

enum { VOLUME_PREFIX = sizeof("/volume/") - 1 };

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

int volume_mount_fat32(StringView drive, const uint8_t *bytes, uint32_t size)
{
    char key[OBJECT_NAME_MAX];
    if (!volume_key(drive, key))
        return FILE_INVALID;
    RamDisk disk;
    Fat32 fat;
    if (!bytes || !ramdisk_init(&disk, bytes, size) || !fat32_mount(&fat, &disk))
        return FILE_IO_ERROR;

    Object *object;
    if (object_create(&volume_type, &object) != OBJECT_OK)
        return FILE_NO_MEMORY;
    Fat32 *body = object_body(object, &volume_type);
    *body = fat;
    ObjectResult result = object_publish(string_view(key, VOLUME_PREFIX + drive.length), object);
    object_release(object);
    if (result == OBJECT_NAME_EXISTS)
        return FILE_EXISTS;
    return result == OBJECT_OK ? 0 : FILE_NO_MEMORY;
}

bool boot_volume_mount(void)
{
    return volume_mount_fat32(STRING_VIEW_LITERAL("boot"), boot_volume_bytes, boot_volume_size) == 0;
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
    if (!i || i + 2 > path.length || path.data[i + 1] != '\\')
        return FILE_INVALID;

    char key[OBJECT_NAME_MAX];
    if (!volume_key(string_view(path.data, i), key))
        return FILE_INVALID;
    ObjectResult lookup = object_lookup(string_view(key, VOLUME_PREFIX + i), &volume_type, object);
    if (lookup != OBJECT_OK)
        return lookup == OBJECT_REFERENCE_LIMIT ? FILE_NO_MEMORY : FILE_NO_DEVICE;

    *relative = string_view(path.data + i + 2, path.length - i - 2);
    return 0;
}

int volume_open(StringView path, VolumeFile *file)
{
    VolumeFile opened;
    StringView relative;
    int result = resolve_volume(path, &opened.volume, &relative);
    if (result < 0)
        return result;
    result = fat32_open(object_body(opened.volume, &volume_type), relative, &opened.cluster, &opened.size);
    if (result < 0) {
        object_release(opened.volume);
        return result;
    }
    opened.offset = 0;
    opened.first_cluster = opened.cluster;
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
    result = fat32_opendir(object_body(opened.volume, &volume_type), relative, &opened.cursor);
    if (result < 0) {
        object_release(opened.volume);
        return result;
    }
    *directory = opened;
    return 0;
}

int volume_readdir(VolumeDirectory *directory, XnfDirEntry *entry)
{
    return fat32_readdir(object_body(directory->volume, &volume_type), &directory->cursor, entry);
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
    int count = fat32_read(object_body(file->volume, &volume_type), &file->cluster,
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
    uint32_t cluster = file->first_cluster;
    /* At a cluster boundary read() advances from the preceding cluster. */
    if (next && next < file->size) {
        int result = fat32_cluster_at(object_body(file->volume, &volume_type), cluster, next - 1);
        if (result < 0)
            return result;
        cluster = (uint32_t)result;
    }
    file->offset = next;
    file->cluster = cluster;
    return (int)next;
}
