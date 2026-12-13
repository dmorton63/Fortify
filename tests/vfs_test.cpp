#include "fortify/systems/filesystem/vfs.h"

#include <cassert>
#include <cstdio>
#include <cstring>

bool filesystem_fat32_list_root(uint8_t source,
                                           filesystem_root_entry *out_entries,
                                           uint64_t max_entries,
                                           uint64_t *out_count) {
    if (source != 1 || out_entries == 0 || out_count == 0) return false;
    if (max_entries < 1) return false;
    std::strcpy(out_entries[0].name_8dot3, "ASSETS");
    out_entries[0].is_directory = true;
    out_entries[0].size_bytes = 0;
    if (max_entries < 2) {
        *out_count = 1;
        return true;
    }
    std::strcpy(out_entries[1].name_8dot3, "HELLO.TXT");
    out_entries[1].is_directory = false;
    out_entries[1].size_bytes = 11;
    *out_count = 2;
    return max_entries >= 2;
}

bool filesystem_fat32_list_directory(
    uint8_t source, const char *path, filesystem_root_entry *out_entries,
    uint64_t max_entries, uint64_t *out_count) {
    if (source != 1 || path == 0 || out_entries == 0 || out_count == 0) return false;
    if (std::strcmp(path, "/") == 0) return filesystem_fat32_list_root(source, out_entries, max_entries, out_count);
    if (std::strcmp(path, "/ASSETS") == 0) {
        std::strcpy(out_entries[0].name_8dot3, "HELLO.TXT");
        out_entries[0].is_directory = false;
        out_entries[0].size_bytes = 11;
        *out_count = 1;
        return true;
    }
    return false;
}

bool filesystem_fat32_read_file(
    uint8_t source, const char *path, uint8_t *out_buffer, uint64_t max_bytes,
    uint64_t *out_bytes, uint64_t *out_checksum) {
    if (source != 1 || path == 0 || out_buffer == 0 || out_bytes == 0) return false;
    if (std::strcmp(path, "/ASSETS/HELLO.TXT") != 0 &&
        std::strcmp(path, "/HELLO.TXT") != 0) return false;
    static const char text[] = "hello world";
    const uint64_t size = sizeof(text) - 1;
    if (size > max_bytes) return false;
    for (uint64_t i = 0; i < size; i++) out_buffer[i] = static_cast<uint8_t>(text[i]);
    *out_bytes = size;
    if (out_checksum != 0) *out_checksum = 0;
    return true;
}

int main() {
    assert(vfs_init());
    assert(!vfs_mounted());
    assert(vfs_mount_fat32(1));
    assert(vfs_mounted() && vfs_mount_source() == 1);

    filesystem_root_entry entries[16] = {};
    uint64_t count = 0;
    assert(vfs_list_directory("/", entries, 16, &count));
    assert(count == 2);

    vfs_stat stat = {};
    assert(vfs_stat_path("/ASSETS/HELLO.TXT", &stat));
    assert(stat.type == vfs_node_type::file && stat.size == 11);
    assert(vfs_stat_path("/ASSETS", &stat));
    assert(stat.type == vfs_node_type::directory);

    uint64_t handle = 0;
    assert(vfs_open("/ASSETS/HELLO.TXT", &handle));
    uint8_t buffer[16] = {};
    assert(vfs_read(handle, 0, buffer, 16) == 11);
    assert(std::memcmp(buffer, "hello world", 11) == 0);
    assert(vfs_read(handle, 6, buffer, 5) == 5);
    assert(std::memcmp(buffer, "world", 5) == 0);
    assert(vfs_close(handle));
    assert(!vfs_close(handle));

    assert(vfs_unmount());
    assert(!vfs_mounted());
    std::puts("PASS: VFS mount, list, stat, open/read/close, and unmount");
}
