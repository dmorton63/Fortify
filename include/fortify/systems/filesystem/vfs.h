#ifndef FORTIFY_VFS_H
#define FORTIFY_VFS_H

#include "fortify/systems/subsystems/subsystems.h"

#include <stdbool.h>
#include <stdint.h>

enum class vfs_node_type : uint8_t {
    none = 0,
    file = 1,
    directory = 2,
};

struct vfs_stat {
    vfs_node_type type;
    uint64_t size;
};

bool vfs_init(void);
bool vfs_mount_fat32(uint8_t source);
bool vfs_unmount(void);
bool vfs_mounted(void);
uint8_t vfs_mount_source(void);
bool vfs_stat_path(const char *path, vfs_stat *out_stat);
bool vfs_list_directory(const char *path, filesystem_root_entry *out_entries,
                        uint64_t max_entries, uint64_t *out_count);
bool vfs_open(const char *path, uint64_t *out_handle);
uint64_t vfs_read(uint64_t handle, uint64_t offset, uint8_t *out_buffer, uint64_t length);
bool vfs_close(uint64_t handle);

#endif
