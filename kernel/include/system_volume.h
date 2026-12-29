/* Read-only namespace for kernel device files under sys:. */
#ifndef XNF_SYSTEM_VOLUME_H
#define XNF_SYSTEM_VOLUME_H

#include "volume.h"

int system_file_open(StringView path, VolumeFile *file);
int system_dir_open(StringView path, VolumeDirectory *directory);
int system_dir_read(VolumeDirectory *directory, XnfDirEntry *entry);

#endif
