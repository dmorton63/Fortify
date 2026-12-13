#include "fortify/systems/filesystem/vfs.h"

namespace {
constexpr uint64_t kMaxHandles = 16;
constexpr uint64_t kFileCacheSize = 4096;

struct vfs_handle {
    bool open;
    char path[128];
    uint8_t cache[kFileCacheSize];
    uint64_t size;
};

bool g_mounted = false;
uint8_t g_mount_source = 1;
vfs_handle g_handles[kMaxHandles];

bool normalize_path(const char *path, char *out_path, uint64_t out_size) {
    if (path == 0 || out_path == 0 || out_size == 0) return false;
    uint64_t input = 0;
    uint64_t output = 0;
    if (path[0] != '/') {
        if (output + 1 >= out_size) return false;
        out_path[output++] = '/';
    }
    while (path[input] != '\0') {
        if (path[input] == '/' && output > 0 &&
            out_path[output - 1] == '/') {
            input++;
            continue;
        }
        if (output + 1 >= out_size) return false;
        out_path[output++] = path[input++];
    }
    if (output == 0) return false;
    if (output > 1 && out_path[output - 1] == '/') output--;
    out_path[output] = '\0';
    return true;
}

uint64_t copy_string(const char *source, char *destination, uint64_t capacity) {
    if (source == 0 || destination == 0 || capacity == 0) return 0;
    uint64_t length = 0;
    while (source[length] != '\0' && length + 1 < capacity) {
        destination[length] = source[length];
        length++;
    }
    destination[length] = '\0';
    return length;
}
}

bool vfs_init(void) {
    g_mounted = false;
    g_mount_source = 1;
    for (uint64_t i = 0; i < kMaxHandles; i++) {
        g_handles[i].open = false;
        g_handles[i].size = 0;
        g_handles[i].path[0] = '\0';
    }
    return true;
}

bool vfs_mount_fat32(uint8_t source) {
    filesystem_root_entry entries[1];
    entries[0].name_8dot3[0] = '\0';
    entries[0].is_directory = false;
    entries[0].size_bytes = 0;
    uint64_t count = 0;
    if (!filesystem_fat32_list_root(source, entries, 1, &count)) return false;
    g_mount_source = source;
    g_mounted = true;
    return true;
}

bool vfs_unmount(void) {
    for (uint64_t i = 0; i < kMaxHandles; i++) g_handles[i].open = false;
    g_mounted = false;
    return true;
}

bool vfs_mounted(void) {
    return g_mounted;
}

uint8_t vfs_mount_source(void) {
    return g_mount_source;
}

bool vfs_stat_path(const char *path, vfs_stat *out_stat) {
    if (!g_mounted || path == 0 || out_stat == 0) return false;
    char normalized[128];
    if (!normalize_path(path, normalized, sizeof(normalized))) return false;
    if (normalized[0] == '/' && normalized[1] == '\0') {
        out_stat->type = vfs_node_type::directory;
        out_stat->size = 0;
        return true;
    }
    filesystem_root_entry entries[16];
    for (uint64_t i = 0; i < 16; i++) {
        entries[i].name_8dot3[0] = '\0';
        entries[i].is_directory = false;
        entries[i].size_bytes = 0;
    }
    uint64_t count = 0;
    char directory[128];
    const char *slash = normalized;
    const char *last_slash = normalized;
    while (*slash != '\0') {
        if (*slash == '/') last_slash = slash;
        slash++;
    }
    if (last_slash == normalized) {
        copy_string("/", directory, sizeof(directory));
    } else {
        const uint64_t length = static_cast<uint64_t>(last_slash - normalized);
        if (length >= sizeof(directory)) return false;
        for (uint64_t i = 0; i < length; i++) directory[i] = normalized[i];
        directory[length] = '\0';
    }
    if (!vfs_list_directory(directory, entries, 16, &count)) return false;
    const char *name = last_slash + 1;
    for (uint64_t i = 0; i < count; i++) {
        const char *candidate = entries[i].name_8dot3;
        if (copy_string(candidate, entries[i].name_8dot3, sizeof(entries[i].name_8dot3)) == 0)
            continue;
        char lowercase_name[16];
        copy_string(name, lowercase_name, sizeof(lowercase_name));
        char upper_name[16];
        char upper_candidate[16];
        copy_string(lowercase_name, upper_name, sizeof(upper_name));
        copy_string(candidate, upper_candidate, sizeof(upper_candidate));
        for (uint64_t c = 0; upper_name[c] != '\0'; c++)
            if (upper_name[c] >= 'a' && upper_name[c] <= 'z') upper_name[c] -= 32;
        for (uint64_t c = 0; upper_candidate[c] != '\0'; c++)
            if (upper_candidate[c] >= 'a' && upper_candidate[c] <= 'z') upper_candidate[c] -= 32;
        bool equal = true;
        for (uint64_t c = 0; upper_name[c] != '\0' || upper_candidate[c] != '\0'; c++) {
            if (upper_name[c] != upper_candidate[c]) equal = false;
        }
        if (!equal) continue;
        out_stat->type = entries[i].is_directory ? vfs_node_type::directory : vfs_node_type::file;
        out_stat->size = entries[i].size_bytes;
        return true;
    }
    return false;
}

bool vfs_list_directory(const char *path, filesystem_root_entry *out_entries,
                        uint64_t max_entries, uint64_t *out_count) {
    if (!g_mounted || out_entries == 0 || out_count == 0 || max_entries == 0) return false;
    char normalized[128];
    if (!normalize_path(path, normalized, sizeof(normalized))) return false;
    return filesystem_fat32_list_directory(g_mount_source, normalized,
                                           out_entries, max_entries, out_count);
}

bool vfs_open(const char *path, uint64_t *out_handle) {
    if (!g_mounted || path == 0 || out_handle == 0) return false;
    char normalized[128];
    if (!normalize_path(path, normalized, sizeof(normalized))) return false;
    vfs_stat stat;
    stat.type = vfs_node_type::none;
    stat.size = 0;
    if (!vfs_stat_path(normalized, &stat) || stat.type != vfs_node_type::file) return false;

    for (uint64_t i = 0; i < kMaxHandles; i++) {
        if (g_handles[i].open) continue;
        uint64_t bytes = 0;
        uint64_t checksum = 0;
        if (!filesystem_fat32_read_file(g_mount_source, normalized,
                                        g_handles[i].cache, kFileCacheSize,
                                        &bytes, &checksum)) {
            return false;
        }
        g_handles[i].open = true;
        g_handles[i].size = bytes;
        copy_string(normalized, g_handles[i].path, sizeof(g_handles[i].path));
        *out_handle = i + 1;
        return true;
    }
    return false;
}

uint64_t vfs_read(uint64_t handle, uint64_t offset, uint8_t *out_buffer, uint64_t length) {
    if (handle == 0 || handle > kMaxHandles || out_buffer == 0 || length == 0) return 0;
    vfs_handle &entry = g_handles[handle - 1];
    if (!entry.open || offset >= entry.size) return 0;
    uint64_t available = entry.size - offset;
    uint64_t copied = available < length ? available : length;
    for (uint64_t i = 0; i < copied; i++) out_buffer[i] = entry.cache[offset + i];
    return copied;
}

bool vfs_close(uint64_t handle) {
    if (handle == 0 || handle > kMaxHandles) return false;
    vfs_handle &entry = g_handles[handle - 1];
    if (!entry.open) return false;
    entry.open = false;
    entry.size = 0;
    entry.path[0] = '\0';
    return true;
}
