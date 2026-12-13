#include "fortify/systems/kernel/runtime_command_filesystem_surface.h"

#include "fortify/systems/kernel/kernel_string.h"
#include "fortify/systems/console/console.h"
#include "fortify/systems/serial/serial.h"
#include "fortify/systems/filesystem/vfs.h"
#include "fortify/systems/subsystems/subsystems.h"

#ifndef FORTIFY_QEMU_SHARE_TAG
#define FORTIFY_QEMU_SHARE_TAG "fortifyshare"
#endif

namespace {
constexpr uint64_t kFsVirtio9pReqStatePending = 1;
constexpr uint64_t kFsVirtio9pReqStateRunning = 2;
constexpr uint64_t kFsVirtio9pReqStateDoneOk = 3;
constexpr uint64_t kFsVirtio9pReqStateDoneErr = 4;

bool g_fs_9p_smoke_active = false;
uint64_t g_fs_9p_smoke_request_id = 0;
uint64_t g_fs_9p_smoke_timeout_ticks = 0;
uint64_t g_fs_9p_smoke_start_tick = 0;

const char *fs_9p_request_state_text(uint64_t state) {
    if (state == kFsVirtio9pReqStatePending) return "pending";
    if (state == kFsVirtio9pReqStateRunning) return "running";
    if (state == kFsVirtio9pReqStateDoneOk) return "done-ok";
    if (state == kFsVirtio9pReqStateDoneErr) return "done-err";
    return "unknown";
}

void log_fs_9p_smoke_result(bool pass,
                            uint64_t request_id,
                            uint64_t state,
                            uint64_t bytes,
                            uint64_t checksum,
                            uint64_t elapsed_ticks,
                            uint64_t timeout_ticks) {
    char request_hex[19];
    char bytes_hex[19];
    char checksum_hex[19];
    char elapsed_hex[19];
    char timeout_hex[19];
    kernel_format_hex64(request_hex, request_id);
    kernel_format_hex64(bytes_hex, bytes);
    kernel_format_hex64(checksum_hex, checksum);
    kernel_format_hex64(elapsed_hex, elapsed_ticks);
    kernel_format_hex64(timeout_hex, timeout_ticks);
    const char *state_text = fs_9p_request_state_text(state);

    serial_write(pass ? "[INFO] filesystem: serial cmd fs-9p-smoke-wait pass id="
                      : "[WARN] filesystem: serial cmd fs-9p-smoke-wait fail id=");
    serial_write(request_hex);
    serial_write(" state=");
    serial_write(state_text);
    serial_write(" bytes=");
    serial_write(bytes_hex);
    serial_write(" checksum=");
    serial_write(checksum_hex);
    serial_write(" elapsed=");
    serial_write(elapsed_hex);
    serial_write(" timeout=");
    serial_write(timeout_hex);
    serial_write(" tick-stall=0\n");

    console_write(pass ? "[INFO] filesystem: serial cmd fs-9p-smoke-wait pass id="
                       : "[WARN] filesystem: serial cmd fs-9p-smoke-wait fail id=");
    console_write(request_hex);
    console_write(" state=");
    console_write(state_text);
    console_write(" bytes=");
    console_write(bytes_hex);
    console_write(" checksum=");
    console_write(checksum_hex);
    console_write(" elapsed=");
    console_write(elapsed_hex);
    console_write(" timeout=");
    console_write(timeout_hex);
    console_write(" tick-stall=0\n");
}

const char *surface_type_name(surface_type type) {
    switch (type) {
        case surface_type::desktop: return "desktop";
        case surface_type::application: return "application";
        case surface_type::document: return "document";
        case surface_type::workspace: return "workspace";
        case surface_type::dashboard: return "dashboard";
        case surface_type::tool: return "tool";
    }
    return "unknown";
}

const char *surface_state_name(surface_state state) {
    switch (state) {
        case surface_state::floating: return "floating";
        case surface_state::docked: return "docked";
        case surface_state::anchored: return "anchored";
        case surface_state::fullscreen: return "fullscreen";
        case surface_state::collapsed: return "collapsed";
        case surface_state::background: return "background";
        case surface_state::modal: return "modal";
        case surface_state::panel: return "panel";
    }
    return "unknown";
}

const char *surface_shell_region_name(surface_shell_region region) {
    switch (region) {
        case surface_shell_region::none: return "none";
        case surface_shell_region::desktop_area: return "desktop-area";
        case surface_shell_region::taskbar_terminal: return "taskbar-terminal";
        case surface_shell_region::taskbar_explorer: return "taskbar-explorer";
        case surface_shell_region::taskbar_tasks: return "taskbar-tasks";
        case surface_shell_region::taskbar_clock: return "taskbar-clock";
        case surface_shell_region::taskbar_system: return "taskbar-system";
    }
    return "unknown";
}

void append_shell_flags(char *out_text, uint64_t out_size, uint64_t shell_flags) {
    if (out_text == 0 || out_size < 2) {
        return;
    }
    out_text[0] = '\0';
    const bool fixed_layout = (shell_flags & surface_shell_flag_fixed_layout) != 0;
    const bool launcher = (shell_flags & surface_shell_flag_launcher) != 0;
    const bool widget = (shell_flags & surface_shell_flag_widget) != 0;
    auto append_token = [&](const char *token) {
        if (token == 0) {
            return;
        }
        uint64_t write_index = 0;
        while (write_index + 1 < out_size && out_text[write_index] != '\0') {
            write_index++;
        }
        if (out_text[0] != '\0' && write_index + 1 < out_size) {
            out_text[write_index++] = ',';
        }
        uint64_t token_index = 0;
        while (write_index + 1 < out_size && token[token_index] != '\0') {
            out_text[write_index++] = token[token_index++];
        }
        out_text[write_index] = '\0';
    };

    if (!fixed_layout && !launcher && !widget) {
        append_token("none");
        return;
    }
    if (fixed_layout) {
        append_token("fixed-layout");
    }
    if (launcher) {
        append_token("launcher");
    }
    if (widget) {
        append_token("widget");
    }
}

void append_surface_chrome_flags(char *out_text, uint64_t out_size, uint64_t chrome_flags) {
    if (out_text == 0 || out_size < 2) {
        return;
    }
    out_text[0] = '\0';
    const bool borderless = (chrome_flags & surface_chrome_flag_borderless) != 0;
    const bool minimize = (chrome_flags & surface_chrome_flag_minimize) != 0;
    const bool maximize = (chrome_flags & surface_chrome_flag_maximize) != 0;
    const bool close = (chrome_flags & surface_chrome_flag_close) != 0;
    const bool resizable = (chrome_flags & surface_chrome_flag_resizable) != 0;
    auto append_token = [&](const char *token) {
        if (token == 0) {
            return;
        }
        uint64_t write_index = 0;
        while (write_index + 1 < out_size && out_text[write_index] != '\0') {
            write_index++;
        }
        if (out_text[0] != '\0' && write_index + 1 < out_size) {
            out_text[write_index++] = ',';
        }
        uint64_t token_index = 0;
        while (write_index + 1 < out_size && token[token_index] != '\0') {
            out_text[write_index++] = token[token_index++];
        }
        out_text[write_index] = '\0';
    };

    if (!borderless && !minimize && !maximize && !close && !resizable) {
        append_token("none");
        return;
    }
    if (borderless) append_token("borderless");
    if (minimize) append_token("minimize");
    if (maximize) append_token("maximize");
    if (close) append_token("close");
    if (resizable) {
        append_token("resizable");
    } else {
        append_token("fixed-size");
    }
}

bool parse_hex_u64_token(const char *token, uint64_t *out_value) {
    if (token == 0 || out_value == 0) {
        return false;
    }
    if (!(token[0] == '0' && (token[1] == 'x' || token[1] == 'X'))) {
        return false;
    }
    uint64_t value = 0;
    uint64_t index = 2;
    if (token[index] == '\0') {
        return false;
    }
    while (token[index] != '\0') {
        const char ch = token[index];
        uint8_t digit = 0xff;
        if (ch >= '0' && ch <= '9') {
            digit = static_cast<uint8_t>(ch - '0');
        } else if (ch >= 'a' && ch <= 'f') {
            digit = static_cast<uint8_t>(10 + (ch - 'a'));
        } else if (ch >= 'A' && ch <= 'F') {
            digit = static_cast<uint8_t>(10 + (ch - 'A'));
        } else {
            return false;
        }
        value = (value << 4) | static_cast<uint64_t>(digit);
        index++;
    }
    *out_value = value;
    return true;
}

bool parse_surface_id_token(const char *token, uint64_t *out_surface_id) {
    if (token == 0 || out_surface_id == 0) {
        return false;
    }
    if (kernel_parse_u64_decimal(token, out_surface_id)) {
        return true;
    }
    return parse_hex_u64_token(token, out_surface_id);
}

bool normalize_surface_title_token(const char *token, char *out_title, uint64_t out_size) {
    if (token == 0 || out_title == 0 || out_size < 2) {
        return false;
    }
    uint64_t write_index = 0;
    for (uint64_t i = 0; token[i] != '\0'; i++) {
        if (write_index + 1 >= out_size) {
            return false;
        }
        char ch = token[i];
        if (ch == '_') {
            ch = ' ';
        }
        if (ch < 0x20 || ch > 0x7e) {
            return false;
        }
        out_title[write_index++] = ch;
    }
    if (write_index == 0) {
        return false;
    }
    out_title[write_index] = '\0';
    return true;
}

bool parse_surface_type_token(const char *token, surface_type *out_type) {
    if (token == 0 || out_type == 0) {
        return false;
    }
    if (kernel_string_equals(token, "desktop")) {
        *out_type = surface_type::desktop;
        return true;
    }
    if (kernel_string_equals(token, "application")) {
        *out_type = surface_type::application;
        return true;
    }
    if (kernel_string_equals(token, "document")) {
        *out_type = surface_type::document;
        return true;
    }
    if (kernel_string_equals(token, "workspace")) {
        *out_type = surface_type::workspace;
        return true;
    }
    if (kernel_string_equals(token, "dashboard")) {
        *out_type = surface_type::dashboard;
        return true;
    }
    if (kernel_string_equals(token, "tool")) {
        *out_type = surface_type::tool;
        return true;
    }
    return false;
}

bool handle_shell_launcher_command(const char *command) {
    if (command == 0) {
        return false;
    }

    surface_shell_region region = surface_shell_region::none;
    const char *status = "ready";
    if (kernel_string_equals(command, "terminal-launch")) {
        region = surface_shell_region::taskbar_terminal;
        status = "terminal";
    } else if (kernel_string_equals(command, "explorer-open")) {
        region = surface_shell_region::taskbar_explorer;
        status = "explorer";
    } else if (kernel_string_equals(command, "tasks-open")) {
        region = surface_shell_region::taskbar_tasks;
        status = "tasks";
    } else if (kernel_string_equals(command, "system-menu-open")) {
        region = surface_shell_region::taskbar_system;
        status = "system";
    } else {
        return false;
    }

    if (!compositor_focus_shell_region(region)) {
        serial_write("[WARN] compositor: serial cmd launcher focus failed (shell region unavailable)\n");
        console_write("[WARN] compositor: serial cmd launcher focus failed (shell region unavailable)\n");
        return true;
    }

    video_set_command_center_last_command(command);
    video_set_command_center_status(status);
    serial_write("[INFO] compositor: serial cmd launcher dispatched ");
    serial_write(command);
    serial_write("\n");
    console_write("[INFO] compositor: serial cmd launcher dispatched ");
    console_write(command);
    console_write("\n");
    return true;
}

void log_fs_9p_probe_snapshot(void) {
    const uint64_t probes = filesystem_virtio_9p_probe_total();
    const uint64_t devices = filesystem_virtio_9p_device_total();
    char probes_hex[19];
    char devices_hex[19];
    kernel_format_hex64(probes_hex, probes);
    kernel_format_hex64(devices_hex, devices);

    serial_write("[INFO] filesystem: serial cmd fs-9p-probe probes=");
    serial_write(probes_hex);
    serial_write(" devices=");
    serial_write(devices_hex);
    serial_write("\n");
    console_write("[INFO] filesystem: serial cmd fs-9p-probe probes=");
    console_write(probes_hex);
    console_write(" devices=");
    console_write(devices_hex);
    console_write("\n");

    if (devices == 0) {
        return;
    }
    const uint64_t bus = filesystem_virtio_9p_last_bus();
    const uint64_t slot = filesystem_virtio_9p_last_slot();
    const uint64_t function = filesystem_virtio_9p_last_function();
    const uint64_t device_id = filesystem_virtio_9p_last_device_id();
    char bus_hex[19];
    char slot_hex[19];
    char function_hex[19];
    char device_hex[19];
    kernel_format_hex64(bus_hex, bus);
    kernel_format_hex64(slot_hex, slot);
    kernel_format_hex64(function_hex, function);
    kernel_format_hex64(device_hex, device_id);

    serial_write("[INFO] filesystem: serial cmd fs-9p-probe last=b");
    serial_write(bus_hex);
    serial_write(":s");
    serial_write(slot_hex);
    serial_write(":f");
    serial_write(function_hex);
    serial_write(" device=");
    serial_write(device_hex);
    serial_write(" tag=");
    serial_write(FORTIFY_QEMU_SHARE_TAG);
    serial_write("\n");

    console_write("[INFO] filesystem: serial cmd fs-9p-probe last=b");
    console_write(bus_hex);
    console_write(":s");
    console_write(slot_hex);
    console_write(":f");
    console_write(function_hex);
    console_write(" device=");
    console_write(device_hex);
    console_write(" tag=");
    console_write(FORTIFY_QEMU_SHARE_TAG);
    console_write("\n");
}
} // namespace

bool kernel_handle_filesystem_surface_runtime_command(const char *command) {
    if (command == 0) {
        return false;
    }
    if (kernel_string_equals(command, "vfs-mount") || kernel_string_starts_with(command, "vfs-mount ")) {
        uint8_t source = 1;
        if (kernel_string_starts_with(command, "vfs-mount ")) {
            if (!kernel_parse_u8_decimal(command + 10, &source)) {
                serial_write("[WARN] filesystem: serial cmd vfs-mount source expects 0..255\n");
                console_write("[WARN] filesystem: serial cmd vfs-mount source expects 0..255\n");
                return true;
            }
        }
        if (!vfs_mount_fat32(source)) {
            serial_write("[WARN] filesystem: serial cmd vfs-mount failed\n");
            console_write("[WARN] filesystem: serial cmd vfs-mount failed\n");
            return true;
        }
        char source_hex[19];
        kernel_format_hex64(source_hex, vfs_mount_source());
        serial_write("[INFO] filesystem: serial cmd vfs-mount type=fat32 source=");
        serial_write(source_hex);
        serial_write("\n");
        console_write("[INFO] filesystem: serial cmd vfs-mount type=fat32 source=");
        console_write(source_hex);
        console_write("\n");
        return true;
    }
    if (kernel_string_equals(command, "vfs-unmount")) {
        (void)vfs_unmount();
        serial_write("[INFO] filesystem: serial cmd vfs-unmount ok\n");
        console_write("[INFO] filesystem: serial cmd vfs-unmount ok\n");
        return true;
    }
    if (kernel_string_starts_with(command, "vfs-ls ")) {
        char path[128];
        uint64_t cursor = 7;
        if (!kernel_parse_token(command, cursor, path, sizeof(path), &cursor)) {
            serial_write("[WARN] filesystem: serial cmd vfs-ls expects <path>\n");
            console_write("[WARN] filesystem: serial cmd vfs-ls expects <path>\n");
            return true;
        }
        filesystem_root_entry entries[16];
        uint64_t count = 0;
        if (!vfs_list_directory(path, entries, 16, &count)) {
            serial_write("[WARN] filesystem: serial cmd vfs-ls failed\n");
            console_write("[WARN] filesystem: serial cmd vfs-ls failed\n");
            return true;
        }
        char count_hex[19];
        kernel_format_hex64(count_hex, count);
        serial_write("[INFO] filesystem: serial cmd vfs-ls path=");
        serial_write(path);
        serial_write(" entries=");
        serial_write(count_hex);
        serial_write("\n");
        console_write("[INFO] filesystem: serial cmd vfs-ls path=");
        console_write(path);
        console_write(" entries=");
        console_write(count_hex);
        console_write("\n");
        return true;
    }
    if (kernel_string_starts_with(command, "vfs-stat ")) {
        char path[128];
        uint64_t cursor = 9;
        if (!kernel_parse_token(command, cursor, path, sizeof(path), &cursor)) {
            serial_write("[WARN] filesystem: serial cmd vfs-stat expects <path>\n");
            console_write("[WARN] filesystem: serial cmd vfs-stat expects <path>\n");
            return true;
        }
        vfs_stat stat;
        stat.type = vfs_node_type::none;
        stat.size = 0;
        if (!vfs_stat_path(path, &stat)) {
            serial_write("[WARN] filesystem: serial cmd vfs-stat failed\n");
            console_write("[WARN] filesystem: serial cmd vfs-stat failed\n");
            return true;
        }
        char size_hex[19];
        kernel_format_hex64(size_hex, stat.size);
        serial_write("[INFO] filesystem: serial cmd vfs-stat path=");
        serial_write(path);
        serial_write(stat.type == vfs_node_type::directory ? " type=dir\n" : " type=file size=");
        if (stat.type == vfs_node_type::file) serial_write(size_hex);
        if (stat.type == vfs_node_type::file) serial_write("\n");
        console_write("[INFO] filesystem: serial cmd vfs-stat path=");
        console_write(path);
        console_write(stat.type == vfs_node_type::directory ? " type=dir\n" : " type=file size=");
        if (stat.type == vfs_node_type::file) console_write(size_hex);
        if (stat.type == vfs_node_type::file) console_write("\n");
        return true;
    }
    if (kernel_string_starts_with(command, "vfs-open ")) {
        char path[128];
        uint64_t cursor = 9;
        if (!kernel_parse_token(command, cursor, path, sizeof(path), &cursor)) {
            serial_write("[WARN] filesystem: serial cmd vfs-open expects <path>\n");
            console_write("[WARN] filesystem: serial cmd vfs-open expects <path>\n");
            return true;
        }
        uint64_t handle = 0;
        if (!vfs_open(path, &handle)) {
            serial_write("[WARN] filesystem: serial cmd vfs-open failed\n");
            console_write("[WARN] filesystem: serial cmd vfs-open failed\n");
            return true;
        }
        char handle_hex[19];
        kernel_format_hex64(handle_hex, handle);
        serial_write("[INFO] filesystem: serial cmd vfs-open handle=");
        serial_write(handle_hex);
        serial_write("\n");
        console_write("[INFO] filesystem: serial cmd vfs-open handle=");
        console_write(handle_hex);
        console_write("\n");
        return true;
    }
    if (kernel_string_starts_with(command, "vfs-read ")) {
        char handle_token[16];
        char offset_token[16];
        char length_token[16];
        uint64_t cursor = 9;
        uint64_t handle = 0;
        uint64_t offset = 0;
        uint64_t length = 256;
        if (!kernel_parse_token(command, cursor, handle_token, sizeof(handle_token), &cursor) ||
            !kernel_parse_u64_decimal(handle_token, &handle)) {
            serial_write("[WARN] filesystem: serial cmd vfs-read expects <handle> [offset] [length]\n");
            console_write("[WARN] filesystem: serial cmd vfs-read expects <handle> [offset] [length]\n");
            return true;
        }
        if (kernel_parse_token(command, cursor, offset_token, sizeof(offset_token), &cursor)) {
            if (!kernel_parse_u64_decimal(offset_token, &offset)) {
                serial_write("[WARN] filesystem: serial cmd vfs-read offset invalid\n");
                console_write("[WARN] filesystem: serial cmd vfs-read offset invalid\n");
                return true;
            }
        }
        if (kernel_parse_token(command, cursor, length_token, sizeof(length_token), &cursor)) {
            if (!kernel_parse_u64_decimal(length_token, &length) ||
                length == 0 || length > 4096) {
                serial_write("[WARN] filesystem: serial cmd vfs-read length expects 1..4096\n");
                console_write("[WARN] filesystem: serial cmd vfs-read length expects 1..4096\n");
                return true;
            }
        }
        uint8_t buffer[4096];
        const uint64_t bytes = vfs_read(handle, offset, buffer, length);
        char handle_hex[19];
        char offset_hex[19];
        char bytes_hex[19];
        kernel_format_hex64(handle_hex, handle);
        kernel_format_hex64(offset_hex, offset);
        kernel_format_hex64(bytes_hex, bytes);
        serial_write("[INFO] filesystem: serial cmd vfs-read handle=");
        serial_write(handle_hex);
        serial_write(" offset=");
        serial_write(offset_hex);
        serial_write(" bytes=");
        serial_write(bytes_hex);
        serial_write("\n");
        console_write("[INFO] filesystem: serial cmd vfs-read handle=");
        console_write(handle_hex);
        console_write(" offset=");
        console_write(offset_hex);
        console_write(" bytes=");
        console_write(bytes_hex);
        console_write("\n");
        return true;
    }
    if (kernel_string_starts_with(command, "vfs-close ")) {
        char handle_token[16];
        uint64_t cursor = 10;
        uint64_t handle = 0;
        if (!kernel_parse_token(command, cursor, handle_token, sizeof(handle_token), &cursor) ||
            !kernel_parse_u64_decimal(handle_token, &handle) ||
            !vfs_close(handle)) {
            serial_write("[WARN] filesystem: serial cmd vfs-close failed\n");
            console_write("[WARN] filesystem: serial cmd vfs-close failed\n");
            return true;
        }
        serial_write("[INFO] filesystem: serial cmd vfs-close ok\n");
        console_write("[INFO] filesystem: serial cmd vfs-close ok\n");
        return true;
    }
    if (handle_shell_launcher_command(command)) {
        return true;
    }
    if (kernel_string_equals(command, "fs-root-ls") || kernel_string_starts_with(command, "fs-root-ls ")) {
        uint8_t source = 1;
        if (kernel_string_starts_with(command, "fs-root-ls ")) {
            if (!kernel_parse_u8_decimal(command + 11, &source)) {
                serial_write("[WARN] filesystem: serial cmd fs-root-ls expects source 0..255\n");
                console_write("[WARN] filesystem: serial cmd fs-root-ls expects source 0..255\n");
                return true;
            }
        }
        filesystem_root_entry entries[16];
        uint64_t count = 0;
        if (!filesystem_fat32_list_root(source, entries, 16, &count)) {
            serial_write("[WARN] filesystem: serial cmd fs-root-ls failed (FAT32 root unavailable)\n");
            console_write("[WARN] filesystem: serial cmd fs-root-ls failed (FAT32 root unavailable)\n");
            return true;
        }

        char source_hex[19];
        char count_hex[19];
        kernel_format_hex64(source_hex, source);
        kernel_format_hex64(count_hex, count);
        serial_write("[INFO] filesystem: serial cmd fs-root-ls source=");
        serial_write(source_hex);
        serial_write(" entries=");
        serial_write(count_hex);
        serial_write("\n");
        console_write("[INFO] filesystem: serial cmd fs-root-ls source=");
        console_write(source_hex);
        console_write(" entries=");
        console_write(count_hex);
        console_write("\n");

        for (uint64_t i = 0; i < count; i++) {
            char index_hex[19];
            char size_hex[19];
            kernel_format_hex64(index_hex, i);
            kernel_format_hex64(size_hex, entries[i].size_bytes);
            serial_write("[INFO] filesystem: root[");
            serial_write(index_hex);
            serial_write("] ");
            serial_write(entries[i].name_8dot3);
            serial_write(entries[i].is_directory ? " type=dir size=" : " type=file size=");
            serial_write(size_hex);
            serial_write("\n");
            console_write("[INFO] filesystem: root[");
            console_write(index_hex);
            console_write("] ");
            console_write(entries[i].name_8dot3);
            console_write(entries[i].is_directory ? " type=dir size=" : " type=file size=");
            console_write(size_hex);
            console_write("\n");
        }
        return true;
    }
    if (kernel_string_starts_with(command, "fs-root-head ")) {
        char name_8dot3[16];
        char source_token[8];
        uint64_t cursor = 13;
        uint8_t source = 1;
        if (!kernel_parse_token(command, cursor, name_8dot3, sizeof(name_8dot3), &cursor)) {
            serial_write("[WARN] filesystem: serial cmd fs-root-head expects <name.EXT> [source]\n");
            console_write("[WARN] filesystem: serial cmd fs-root-head expects <name.EXT> [source]\n");
            return true;
        }
        if (kernel_parse_token(command, cursor, source_token, sizeof(source_token), &cursor)) {
            if (!kernel_parse_u8_decimal(source_token, &source)) {
                serial_write("[WARN] filesystem: serial cmd fs-root-head source expects 0..255\n");
                console_write("[WARN] filesystem: serial cmd fs-root-head source expects 0..255\n");
                return true;
            }
            char extra_token[4];
            if (kernel_parse_token(command, cursor, extra_token, sizeof(extra_token), 0)) {
                serial_write("[WARN] filesystem: serial cmd fs-root-head accepts only <name.EXT> [source]\n");
                console_write("[WARN] filesystem: serial cmd fs-root-head accepts only <name.EXT> [source]\n");
                return true;
            }
        }

        uint64_t read_bytes = 0;
        uint64_t checksum = 0;
        if (!filesystem_fat32_read_root_file_head(source, name_8dot3, 256, &read_bytes, &checksum)) {
            serial_write("[WARN] filesystem: serial cmd fs-root-head failed (file/root unavailable)\n");
            console_write("[WARN] filesystem: serial cmd fs-root-head failed (file/root unavailable)\n");
            return true;
        }

        char source_hex[19];
        char bytes_hex[19];
        char checksum_hex[19];
        kernel_format_hex64(source_hex, source);
        kernel_format_hex64(bytes_hex, read_bytes);
        kernel_format_hex64(checksum_hex, checksum);
        serial_write("[INFO] filesystem: serial cmd fs-root-head file=");
        serial_write(name_8dot3);
        serial_write(" source=");
        serial_write(source_hex);
        serial_write(" bytes=");
        serial_write(bytes_hex);
        serial_write(" checksum=");
        serial_write(checksum_hex);
        serial_write("\n");
        console_write("[INFO] filesystem: serial cmd fs-root-head file=");
        console_write(name_8dot3);
        console_write(" source=");
        console_write(source_hex);
        console_write(" bytes=");
        console_write(bytes_hex);
        console_write(" checksum=");
        console_write(checksum_hex);
        console_write("\n");
        return true;
    }
    if (kernel_string_starts_with(command, "fs-root-read ")) {
        char name_8dot3[16];
        char max_bytes_token[16];
        char source_token[8];
        uint64_t cursor = 13;
        uint8_t source = 1;
        uint64_t max_bytes = 4096;
        if (!kernel_parse_token(command, cursor, name_8dot3, sizeof(name_8dot3), &cursor)) {
            serial_write("[WARN] filesystem: serial cmd fs-root-read expects <name.EXT> [max-bytes] [source]\n");
            console_write("[WARN] filesystem: serial cmd fs-root-read expects <name.EXT> [max-bytes] [source]\n");
            return true;
        }
        if (kernel_parse_token(command, cursor, max_bytes_token, sizeof(max_bytes_token), &cursor)) {
            if (!kernel_parse_u64_decimal(max_bytes_token, &max_bytes) || max_bytes == 0 || max_bytes > 4096) {
                serial_write("[WARN] filesystem: serial cmd fs-root-read max-bytes expects 1..4096\n");
                console_write("[WARN] filesystem: serial cmd fs-root-read max-bytes expects 1..4096\n");
                return true;
            }
        }
        if (kernel_parse_token(command, cursor, source_token, sizeof(source_token), &cursor)) {
            if (!kernel_parse_u8_decimal(source_token, &source)) {
                serial_write("[WARN] filesystem: serial cmd fs-root-read source expects 0..255\n");
                console_write("[WARN] filesystem: serial cmd fs-root-read source expects 0..255\n");
                return true;
            }
        }
        char extra_token[4];
        if (kernel_parse_token(command, cursor, extra_token, sizeof(extra_token), 0)) {
            serial_write("[WARN] filesystem: serial cmd fs-root-read accepts only <name.EXT> [max-bytes] [source]\n");
            console_write("[WARN] filesystem: serial cmd fs-root-read accepts only <name.EXT> [max-bytes] [source]\n");
            return true;
        }

        uint8_t buffer[4096];
        uint64_t read_bytes = 0;
        uint64_t checksum = 0;
        if (!filesystem_fat32_read_root_file_bytes(source, name_8dot3, buffer,
                                                   max_bytes, &read_bytes, &checksum)) {
            serial_write("[WARN] filesystem: serial cmd fs-root-read failed (file/root unavailable)\n");
            console_write("[WARN] filesystem: serial cmd fs-root-read failed (file/root unavailable)\n");
            return true;
        }

        char source_hex[19];
        char bytes_hex[19];
        char checksum_hex[19];
        kernel_format_hex64(source_hex, source);
        kernel_format_hex64(bytes_hex, read_bytes);
        kernel_format_hex64(checksum_hex, checksum);
        serial_write("[INFO] filesystem: serial cmd fs-root-read file=");
        serial_write(name_8dot3);
        serial_write(" source=");
        serial_write(source_hex);
        serial_write(" bytes=");
        serial_write(bytes_hex);
        serial_write(" checksum=");
        serial_write(checksum_hex);
        serial_write("\n");
        console_write("[INFO] filesystem: serial cmd fs-root-read file=");
        console_write(name_8dot3);
        console_write(" source=");
        console_write(source_hex);
        console_write(" bytes=");
        console_write(bytes_hex);
        console_write(" checksum=");
        console_write(checksum_hex);
        console_write("\n");
        return true;
    }
    if (kernel_string_starts_with(command, "fs-list ")) {
        char path[128];
        char source_token[8];
        uint64_t cursor = 8;
        uint8_t source = 1;
        if (!kernel_parse_token(command, cursor, path, sizeof(path), &cursor)) {
            serial_write("[WARN] filesystem: serial cmd fs-list expects <path> [source]\n");
            console_write("[WARN] filesystem: serial cmd fs-list expects <path> [source]\n");
            return true;
        }
        if (kernel_parse_token(command, cursor, source_token, sizeof(source_token), &cursor)) {
            if (!kernel_parse_u8_decimal(source_token, &source)) {
                serial_write("[WARN] filesystem: serial cmd fs-list source expects 0..255\n");
                console_write("[WARN] filesystem: serial cmd fs-list source expects 0..255\n");
                return true;
            }
        }
        char extra_token[4];
        if (kernel_parse_token(command, cursor, extra_token, sizeof(extra_token), 0)) {
            serial_write("[WARN] filesystem: serial cmd fs-list accepts only <path> [source]\n");
            console_write("[WARN] filesystem: serial cmd fs-list accepts only <path> [source]\n");
            return true;
        }

        filesystem_root_entry entries[16];
        uint64_t count = 0;
        if (!filesystem_fat32_list_directory(source, path, entries, 16, &count)) {
            serial_write("[WARN] filesystem: serial cmd fs-list failed (path unavailable)\n");
            console_write("[WARN] filesystem: serial cmd fs-list failed (path unavailable)\n");
            return true;
        }
        char count_hex[19];
        kernel_format_hex64(count_hex, count);
        serial_write("[INFO] filesystem: serial cmd fs-list path=");
        serial_write(path);
        serial_write(" entries=");
        serial_write(count_hex);
        serial_write("\n");
        console_write("[INFO] filesystem: serial cmd fs-list path=");
        console_write(path);
        console_write(" entries=");
        console_write(count_hex);
        console_write("\n");
        for (uint64_t i = 0; i < count; i++) {
            char size_hex[19];
            kernel_format_hex64(size_hex, entries[i].size_bytes);
            serial_write("[INFO] filesystem: ");
            serial_write(entries[i].name_8dot3);
            serial_write(entries[i].is_directory ? " type=dir\n" : " type=file size=");
            if (!entries[i].is_directory) serial_write(size_hex);
            if (!entries[i].is_directory) serial_write("\n");
            console_write("[INFO] filesystem: ");
            console_write(entries[i].name_8dot3);
            console_write(entries[i].is_directory ? " type=dir\n" : " type=file size=");
            if (!entries[i].is_directory) console_write(size_hex);
            if (!entries[i].is_directory) console_write("\n");
        }
        return true;
    }
    if (kernel_string_starts_with(command, "fs-read ")) {
        char path[128];
        char max_bytes_token[16];
        char source_token[8];
        uint64_t cursor = 8;
        uint8_t source = 1;
        uint64_t max_bytes = 4096;
        if (!kernel_parse_token(command, cursor, path, sizeof(path), &cursor)) {
            serial_write("[WARN] filesystem: serial cmd fs-read expects <path> [max-bytes] [source]\n");
            console_write("[WARN] filesystem: serial cmd fs-read expects <path> [max-bytes] [source]\n");
            return true;
        }
        if (kernel_parse_token(command, cursor, max_bytes_token, sizeof(max_bytes_token), &cursor)) {
            if (!kernel_parse_u64_decimal(max_bytes_token, &max_bytes) ||
                max_bytes == 0 || max_bytes > 4096) {
                serial_write("[WARN] filesystem: serial cmd fs-read max-bytes expects 1..4096\n");
                console_write("[WARN] filesystem: serial cmd fs-read max-bytes expects 1..4096\n");
                return true;
            }
        }
        if (kernel_parse_token(command, cursor, source_token, sizeof(source_token), &cursor)) {
            if (!kernel_parse_u8_decimal(source_token, &source)) {
                serial_write("[WARN] filesystem: serial cmd fs-read source expects 0..255\n");
                console_write("[WARN] filesystem: serial cmd fs-read source expects 0..255\n");
                return true;
            }
        }
        char extra_token[4];
        if (kernel_parse_token(command, cursor, extra_token, sizeof(extra_token), 0)) {
            serial_write("[WARN] filesystem: serial cmd fs-read accepts only <path> [max-bytes] [source]\n");
            console_write("[WARN] filesystem: serial cmd fs-read accepts only <path> [max-bytes] [source]\n");
            return true;
        }

        uint8_t buffer[4096];
        uint64_t read_bytes = 0;
        uint64_t checksum = 0;
        if (!filesystem_fat32_read_file(source, path, buffer, max_bytes,
                                        &read_bytes, &checksum)) {
            serial_write("[WARN] filesystem: serial cmd fs-read failed (path unavailable)\n");
            console_write("[WARN] filesystem: serial cmd fs-read failed (path unavailable)\n");
            return true;
        }
        char bytes_hex[19];
        char checksum_hex[19];
        kernel_format_hex64(bytes_hex, read_bytes);
        kernel_format_hex64(checksum_hex, checksum);
        serial_write("[INFO] filesystem: serial cmd fs-read path=");
        serial_write(path);
        serial_write(" bytes=");
        serial_write(bytes_hex);
        serial_write(" checksum=");
        serial_write(checksum_hex);
        serial_write("\n");
        console_write("[INFO] filesystem: serial cmd fs-read path=");
        console_write(path);
        console_write(" bytes=");
        console_write(bytes_hex);
        console_write(" checksum=");
        console_write(checksum_hex);
        console_write("\n");
        return true;
    }
    if (kernel_string_equals(command, "fs-9p-probe")) {
        filesystem_probe_virtio_9p();
        log_fs_9p_probe_snapshot();
        return true;
    }
    if (kernel_string_equals(command, "fs-9p-mode")) {
        const bool experimental = filesystem_virtio_9p_share_experimental_mode_enabled();
        serial_write("[INFO] filesystem: serial cmd fs-9p-mode ");
        serial_write(experimental ? "experimental\n" : "safe\n");
        console_write("[INFO] filesystem: serial cmd fs-9p-mode ");
        console_write(experimental ? "experimental\n" : "safe\n");
        return true;
    }
    if (kernel_string_starts_with(command, "fs-9p-mode ")) {
        char mode_token[16];
        uint64_t cursor = 11;
        if (!kernel_parse_token(command, cursor, mode_token, sizeof(mode_token), &cursor)) {
            serial_write("[WARN] filesystem: serial cmd fs-9p-mode expects [safe|experimental]\n");
            console_write("[WARN] filesystem: serial cmd fs-9p-mode expects [safe|experimental]\n");
            return true;
        }
        char extra_token[4];
        if (kernel_parse_token(command, cursor, extra_token, sizeof(extra_token), 0)) {
            serial_write("[WARN] filesystem: serial cmd fs-9p-mode accepts only [safe|experimental]\n");
            console_write("[WARN] filesystem: serial cmd fs-9p-mode accepts only [safe|experimental]\n");
            return true;
        }
        bool enabled = false;
        if (kernel_string_equals(mode_token, "safe")) {
            enabled = false;
        } else if (kernel_string_equals(mode_token, "experimental")) {
            enabled = true;
        } else {
            serial_write("[WARN] filesystem: serial cmd fs-9p-mode expects [safe|experimental]\n");
            console_write("[WARN] filesystem: serial cmd fs-9p-mode expects [safe|experimental]\n");
            return true;
        }
        const bool applied = filesystem_set_virtio_9p_share_experimental_mode(enabled);
        if (!applied && enabled) {
            serial_write("[WARN] filesystem: serial cmd fs-9p-mode experimental blocked in share builds (lock-guard active)\n");
            console_write("[WARN] filesystem: serial cmd fs-9p-mode experimental blocked in share builds (lock-guard active)\n");
            return true;
        }
        serial_write("[INFO] filesystem: serial cmd fs-9p-mode set=");
        serial_write(enabled ? "experimental" : "safe");
        serial_write(enabled ? " (warning: true virtio-9p execution may lock under share mode)\n"
                             : " (share-safe gating active)\n");
        console_write("[INFO] filesystem: serial cmd fs-9p-mode set=");
        console_write(enabled ? "experimental" : "safe");
        console_write(enabled ? " (warning: true virtio-9p execution may lock under share mode)\n"
                              : " (share-safe gating active)\n");
        return true;
    }
    if (kernel_string_starts_with(command, "fs-9p-head ")) {
        char path[64];
        char max_bytes_token[16];
        uint64_t cursor = 11;
        uint64_t max_bytes = 256;
        if (!kernel_parse_token(command, cursor, path, sizeof(path), &cursor)) {
            serial_write("[WARN] filesystem: serial cmd fs-9p-head expects <path> [max-bytes]\n");
            console_write("[WARN] filesystem: serial cmd fs-9p-head expects <path> [max-bytes]\n");
            return true;
        }
        if (kernel_parse_token(command, cursor, max_bytes_token, sizeof(max_bytes_token), &cursor)) {
            if (!kernel_parse_u64_decimal(max_bytes_token, &max_bytes) || max_bytes == 0 || max_bytes > 2048) {
                serial_write("[WARN] filesystem: serial cmd fs-9p-head max-bytes expects 1..2048\n");
                console_write("[WARN] filesystem: serial cmd fs-9p-head max-bytes expects 1..2048\n");
                return true;
            }
            char extra_token[4];
            if (kernel_parse_token(command, cursor, extra_token, sizeof(extra_token), 0)) {
                serial_write("[WARN] filesystem: serial cmd fs-9p-head accepts only <path> [max-bytes]\n");
                console_write("[WARN] filesystem: serial cmd fs-9p-head accepts only <path> [max-bytes]\n");
                return true;
            }
        }

        uint64_t request_id = 0;
        if (!filesystem_virtio_9p_head_request_submit(path, max_bytes, &request_id)) {
            serial_write("[WARN] filesystem: serial cmd fs-9p-head queue full/unavailable\n");
            console_write("[WARN] filesystem: serial cmd fs-9p-head queue full/unavailable\n");
            return true;
        }
        char request_hex[19];
        kernel_format_hex64(request_hex, request_id);
        serial_write("[INFO] filesystem: serial cmd fs-9p-head queued id=");
        serial_write(request_hex);
        serial_write(" file=");
        serial_write(path);
        serial_write("\n");
        console_write("[INFO] filesystem: serial cmd fs-9p-head queued id=");
        console_write(request_hex);
        console_write(" file=");
        console_write(path);
        console_write("\n");
        return true;
    }
    if (kernel_string_starts_with(command, "fs-9p-head-status ")) {
        uint64_t request_id = 0;
        if (!kernel_parse_u64_decimal(command + 18, &request_id) || request_id == 0) {
            serial_write("[WARN] filesystem: serial cmd fs-9p-head-status expects request-id\n");
            console_write("[WARN] filesystem: serial cmd fs-9p-head-status expects request-id\n");
            return true;
        }
        uint64_t state = 0;
        uint64_t bytes = 0;
        uint64_t checksum = 0;
        if (!filesystem_virtio_9p_head_request_status(request_id, &state, &bytes, &checksum)) {
            serial_write("[WARN] filesystem: serial cmd fs-9p-head-status request not found\n");
            console_write("[WARN] filesystem: serial cmd fs-9p-head-status request not found\n");
            return true;
        }

        char id_hex[19];
        char bytes_hex[19];
        char checksum_hex[19];
        kernel_format_hex64(id_hex, request_id);
        kernel_format_hex64(bytes_hex, bytes);
        kernel_format_hex64(checksum_hex, checksum);
        serial_write("[INFO] filesystem: serial cmd fs-9p-head-status id=");
        serial_write(id_hex);
        serial_write(" state=");
        console_write("[INFO] filesystem: serial cmd fs-9p-head-status id=");
        console_write(id_hex);
        console_write(" state=");

        const char *state_text = fs_9p_request_state_text(state);
        serial_write(state_text);
        serial_write(" bytes=");
        serial_write(bytes_hex);
        serial_write(" checksum=");
        serial_write(checksum_hex);
        serial_write("\n");

        console_write(state_text);
        console_write(" bytes=");
        console_write(bytes_hex);
        console_write(" checksum=");
        console_write(checksum_hex);
        console_write("\n");
        return true;
    }
    if (kernel_string_equals(command, "fs-9p-stats")) {
        char submit_hex[19];
        char done_hex[19];
        char done_ok_hex[19];
        char done_err_hex[19];
        char pending_hex[19];
        char running_hex[19];
        char claimed_hex[19];
        char bridge_ok_hex[19];
        char bridge_err_hex[19];
        char bridge_empty_hex[19];
        char worker_ok_hex[19];
        char worker_err_hex[19];
        char enqueue_hex[19];
        char enqueue_fail_hex[19];
        char mode_block_hex[19];
        char submit_invalid_hex[19];
        char submit_timeout_hex[19];
        char submit_short_hex[19];
        char proto_packet_hex[19];
        char proto_tag_hex[19];
        char proto_error_hex[19];
        char proto_type_hex[19];
        kernel_format_hex64(submit_hex, filesystem_virtio_9p_head_request_submit_total());
        kernel_format_hex64(done_hex, filesystem_virtio_9p_head_request_done_total());
        kernel_format_hex64(done_ok_hex, filesystem_virtio_9p_head_request_done_ok_total());
        kernel_format_hex64(done_err_hex, filesystem_virtio_9p_head_request_done_err_total());
        kernel_format_hex64(pending_hex, filesystem_virtio_9p_head_request_pending_total());
        kernel_format_hex64(running_hex, filesystem_virtio_9p_head_request_running_total());
        kernel_format_hex64(claimed_hex, filesystem_virtio_9p_head_request_claimed_total());
        kernel_format_hex64(bridge_ok_hex, filesystem_virtio_9p_head_request_done_bridge_ok_total());
        kernel_format_hex64(bridge_err_hex, filesystem_virtio_9p_head_request_done_bridge_err_total());
        kernel_format_hex64(bridge_empty_hex, filesystem_virtio_9p_bridge_empty_total());
        kernel_format_hex64(worker_ok_hex, filesystem_virtio_9p_head_request_done_worker_ok_total());
        kernel_format_hex64(worker_err_hex, filesystem_virtio_9p_head_request_done_worker_err_total());
        kernel_format_hex64(enqueue_hex, filesystem_virtio_9p_head_request_enqueue_worker_total());
        kernel_format_hex64(enqueue_fail_hex, filesystem_virtio_9p_head_request_enqueue_worker_fail_total());
        kernel_format_hex64(mode_block_hex, filesystem_virtio_9p_mode_blocked_total());
        kernel_format_hex64(submit_invalid_hex, filesystem_virtio_9p_submit_invalid_total());
        kernel_format_hex64(submit_timeout_hex, filesystem_virtio_9p_submit_timeout_total());
        kernel_format_hex64(submit_short_hex, filesystem_virtio_9p_submit_short_response_total());
        kernel_format_hex64(proto_packet_hex, filesystem_virtio_9p_proto_packet_invalid_total());
        kernel_format_hex64(proto_tag_hex, filesystem_virtio_9p_proto_tag_mismatch_total());
        kernel_format_hex64(proto_error_hex, filesystem_virtio_9p_proto_error_reply_total());
        kernel_format_hex64(proto_type_hex, filesystem_virtio_9p_proto_type_mismatch_total());

        serial_write("[INFO] filesystem: serial cmd fs-9p-stats submit/done(ok/err)=");
        serial_write(submit_hex);
        serial_write("/");
        serial_write(done_hex);
        serial_write("(");
        serial_write(done_ok_hex);
        serial_write("/");
        serial_write(done_err_hex);
        serial_write(") state(pending/running/claimed)=");
        serial_write(pending_hex);
        serial_write("/");
        serial_write(running_hex);
        serial_write("/");
        serial_write(claimed_hex);
        serial_write(" path(bridge ok/err worker ok/err)=");
        serial_write(bridge_ok_hex);
        serial_write("/");
        serial_write(bridge_err_hex);
        serial_write(" empty=");
        serial_write(bridge_empty_hex);
        serial_write(" ");
        serial_write(worker_ok_hex);
        serial_write("/");
        serial_write(worker_err_hex);
        serial_write(" enqueue(req/fail)=");
        serial_write(enqueue_hex);
        serial_write("/");
        serial_write(enqueue_fail_hex);
        serial_write(" mode-block=");
        serial_write(mode_block_hex);
        serial_write(" submit(invalid/timeout/short)=");
        serial_write(submit_invalid_hex);
        serial_write("/");
        serial_write(submit_timeout_hex);
        serial_write("/");
        serial_write(submit_short_hex);
        serial_write(" proto(packet/tag/error/type)=");
        serial_write(proto_packet_hex);
        serial_write("/");
        serial_write(proto_tag_hex);
        serial_write("/");
        serial_write(proto_error_hex);
        serial_write("/");
        serial_write(proto_type_hex);
        serial_write("\n");

        console_write("[INFO] filesystem: serial cmd fs-9p-stats submit/done(ok/err)=");
        console_write(submit_hex);
        console_write("/");
        console_write(done_hex);
        console_write("(");
        console_write(done_ok_hex);
        console_write("/");
        console_write(done_err_hex);
        console_write(") state(pending/running/claimed)=");
        console_write(pending_hex);
        console_write("/");
        console_write(running_hex);
        console_write("/");
        console_write(claimed_hex);
        console_write(" path(bridge ok/err worker ok/err)=");
        console_write(bridge_ok_hex);
        console_write("/");
        console_write(bridge_err_hex);
        console_write(" empty=");
        console_write(bridge_empty_hex);
        console_write(" ");
        console_write(worker_ok_hex);
        console_write("/");
        console_write(worker_err_hex);
        console_write(" enqueue(req/fail)=");
        console_write(enqueue_hex);
        console_write("/");
        console_write(enqueue_fail_hex);
        console_write(" mode-block=");
        console_write(mode_block_hex);
        console_write(" submit(invalid/timeout/short)=");
        console_write(submit_invalid_hex);
        console_write("/");
        console_write(submit_timeout_hex);
        console_write("/");
        console_write(submit_short_hex);
        console_write(" proto(packet/tag/error/type)=");
        console_write(proto_packet_hex);
        console_write("/");
        console_write(proto_tag_hex);
        console_write("/");
        console_write(proto_error_hex);
        console_write("/");
        console_write(proto_type_hex);
        console_write("\n");
        return true;
    }
    if (kernel_string_equals(command, "fs-9p-reset-stats")) {
        uint64_t active_requests = 0;
        if (filesystem_virtio_9p_head_request_reset_stats(&active_requests)) {
            serial_write("[INFO] filesystem: serial cmd fs-9p-reset-stats reset=ok\n");
            console_write("[INFO] filesystem: serial cmd fs-9p-reset-stats reset=ok\n");
        } else {
            char active_hex[19];
            kernel_format_hex64(active_hex, active_requests);
            serial_write("[WARN] filesystem: serial cmd fs-9p-reset-stats reset=blocked active=");
            serial_write(active_hex);
            serial_write("\n");
            console_write("[WARN] filesystem: serial cmd fs-9p-reset-stats reset=blocked active=");
            console_write(active_hex);
            console_write("\n");
        }
        return true;
    }
    if (kernel_string_starts_with(command, "fs-9p-smoke-wait ")) {
        char path[64];
        char max_bytes_token[16];
        char timeout_token[16];
        uint64_t cursor = 17;
        uint64_t max_bytes = 256;
        uint64_t timeout_ticks = 600;
        if (!kernel_parse_token(command, cursor, path, sizeof(path), &cursor)) {
            serial_write("[WARN] filesystem: serial cmd fs-9p-smoke-wait expects <path> [max-bytes] [timeout-ticks]\n");
            console_write("[WARN] filesystem: serial cmd fs-9p-smoke-wait expects <path> [max-bytes] [timeout-ticks]\n");
            return true;
        }
        if (kernel_parse_token(command, cursor, max_bytes_token, sizeof(max_bytes_token), &cursor)) {
            if (!kernel_parse_u64_decimal(max_bytes_token, &max_bytes) || max_bytes == 0 || max_bytes > 2048) {
                serial_write("[WARN] filesystem: serial cmd fs-9p-smoke-wait max-bytes expects 1..2048\n");
                console_write("[WARN] filesystem: serial cmd fs-9p-smoke-wait max-bytes expects 1..2048\n");
                return true;
            }
            if (kernel_parse_token(command, cursor, timeout_token, sizeof(timeout_token), &cursor)) {
                if (!kernel_parse_u64_decimal(timeout_token, &timeout_ticks) ||
                    timeout_ticks == 0 || timeout_ticks > 10000) {
                    serial_write("[WARN] filesystem: serial cmd fs-9p-smoke-wait timeout expects 1..10000 ticks\n");
                    console_write("[WARN] filesystem: serial cmd fs-9p-smoke-wait timeout expects 1..10000 ticks\n");
                    return true;
                }
            }
        }
        char extra_token[4];
        if (kernel_parse_token(command, cursor, extra_token, sizeof(extra_token), 0)) {
            serial_write("[WARN] filesystem: serial cmd fs-9p-smoke-wait accepts only <path> [max-bytes] [timeout-ticks]\n");
            console_write("[WARN] filesystem: serial cmd fs-9p-smoke-wait accepts only <path> [max-bytes] [timeout-ticks]\n");
            return true;
        }

        if (filesystem_virtio_9p_device_total() == 0) {
            (void)filesystem_probe_virtio_9p();
        }
        if (filesystem_virtio_9p_device_total() == 0) {
            char probes_hex[19];
            char devices_hex[19];
            kernel_format_hex64(probes_hex, filesystem_virtio_9p_probe_total());
            kernel_format_hex64(devices_hex, filesystem_virtio_9p_device_total());
            serial_write("[WARN] filesystem: serial cmd fs-9p-smoke-wait fail no-device probes/devices=");
            serial_write(probes_hex);
            serial_write("/");
            serial_write(devices_hex);
            serial_write("\n");
            console_write("[WARN] filesystem: serial cmd fs-9p-smoke-wait fail no-device probes/devices=");
            console_write(probes_hex);
            console_write("/");
            console_write(devices_hex);
            console_write("\n");
            return true;
        }
        if (g_fs_9p_smoke_active) {
            serial_write("[WARN] filesystem: serial cmd fs-9p-smoke-wait busy (already running)\n");
            console_write("[WARN] filesystem: serial cmd fs-9p-smoke-wait busy (already running)\n");
            return true;
        }

        uint64_t request_id = 0;
        if (!filesystem_virtio_9p_head_request_submit(path, max_bytes, &request_id)) {
            serial_write("[WARN] filesystem: serial cmd fs-9p-smoke-wait fail submit\n");
            console_write("[WARN] filesystem: serial cmd fs-9p-smoke-wait fail submit\n");
            return true;
        }

        g_fs_9p_smoke_active = true;
        g_fs_9p_smoke_request_id = request_id;
        g_fs_9p_smoke_timeout_ticks = timeout_ticks;
        g_fs_9p_smoke_start_tick = timer_ticks();

        char request_hex[19];
        char timeout_hex[19];
        kernel_format_hex64(request_hex, request_id);
        kernel_format_hex64(timeout_hex, timeout_ticks);
        serial_write("[INFO] filesystem: serial cmd fs-9p-smoke-wait armed id=");
        serial_write(request_hex);
        serial_write(" timeout=");
        serial_write(timeout_hex);
        serial_write(" (result logs asynchronously)\n");
        console_write("[INFO] filesystem: serial cmd fs-9p-smoke-wait armed id=");
        console_write(request_hex);
        console_write(" timeout=");
        console_write(timeout_hex);
        console_write(" (result logs asynchronously)\n");
        return true;
    }
    if (kernel_string_starts_with(command, "surface-create ")) {
        char type_token[24];
        char title_token[32];
        uint64_t cursor = 15;
        surface_type type = surface_type::application;
        if (!kernel_parse_token(command, cursor, type_token, sizeof(type_token), &cursor) ||
            !parse_surface_type_token(type_token, &type)) {
            serial_write("[WARN] compositor: serial cmd surface-create expects <desktop|application|document|workspace|dashboard|tool> <title>\n");
            console_write("[WARN] compositor: serial cmd surface-create expects <desktop|application|document|workspace|dashboard|tool> <title>\n");
            return true;
        }
        if (!kernel_parse_token(command, cursor, title_token, sizeof(title_token), &cursor)) {
            serial_write("[WARN] compositor: serial cmd surface-create expects title token (use '_' for spaces)\n");
            console_write("[WARN] compositor: serial cmd surface-create expects title token (use '_' for spaces)\n");
            return true;
        }
        char extra_token[4];
        if (kernel_parse_token(command, cursor, extra_token, sizeof(extra_token), 0)) {
            serial_write("[WARN] compositor: serial cmd surface-create accepts only <type> <title>\n");
            console_write("[WARN] compositor: serial cmd surface-create accepts only <type> <title>\n");
            return true;
        }
        uint64_t surface_id = 0;
        if (!compositor_surface_create(type, title_token, 0, &surface_id)) {
            serial_write("[WARN] compositor: serial cmd surface-create failed (compositor/full/invalid)\n");
            console_write("[WARN] compositor: serial cmd surface-create failed (compositor/full/invalid)\n");
            return true;
        }
        char id_hex[19];
        kernel_format_hex64(id_hex, surface_id);
        serial_write("[INFO] compositor: serial cmd surface-create id=");
        serial_write(id_hex);
        serial_write(" type=");
        serial_write(surface_type_name(type));
        serial_write(" title=");
        serial_write(title_token);
        serial_write("\n");
        console_write("[INFO] compositor: serial cmd surface-create id=");
        console_write(id_hex);
        console_write(" type=");
        console_write(surface_type_name(type));
        console_write(" title=");
        console_write(title_token);
        console_write("\n");
        return true;
    }
    if (kernel_string_starts_with(command, "surface-focus ")) {
        char target_token[40];
        uint64_t cursor = 14;
        if (!kernel_parse_token(command, cursor, target_token, sizeof(target_token), &cursor)) {
            serial_write("[WARN] compositor: serial cmd surface-focus expects <id|title> (use '_' for spaces)\n");
            console_write("[WARN] compositor: serial cmd surface-focus expects <id|title> (use '_' for spaces)\n");
            return true;
        }
        char extra_token[4];
        if (kernel_parse_token(command, cursor, extra_token, sizeof(extra_token), 0)) {
            serial_write("[WARN] compositor: serial cmd surface-focus accepts only <id|title>\n");
            console_write("[WARN] compositor: serial cmd surface-focus accepts only <id|title>\n");
            return true;
        }

        uint64_t focused_id = 0;
        bool focused = false;
        if (parse_surface_id_token(target_token, &focused_id)) {
            focused = compositor_focus_surface_id(focused_id);
        } else {
            char normalized_title[32];
            if (!normalize_surface_title_token(target_token, normalized_title, sizeof(normalized_title))) {
                serial_write("[WARN] compositor: serial cmd surface-focus invalid title token\n");
                console_write("[WARN] compositor: serial cmd surface-focus invalid title token\n");
                return true;
            }
            const uint64_t count = compositor_surface_count();
            for (uint64_t i = 0; i < count; i++) {
                surface_info info = {};
                if (!compositor_surface_get(i, &info)) {
                    continue;
                }
                if (!kernel_string_equals(info.title, normalized_title)) {
                    continue;
                }
                focused = compositor_focus_surface_id(info.id);
                focused_id = info.id;
                break;
            }
        }

        if (!focused) {
            serial_write("[WARN] compositor: serial cmd surface-focus failed (surface not found)\n");
            console_write("[WARN] compositor: serial cmd surface-focus failed (surface not found)\n");
            return true;
        }

        char id_hex[19];
        kernel_format_hex64(id_hex, focused_id);
        serial_write("[INFO] compositor: serial cmd surface-focus id=");
        serial_write(id_hex);
        serial_write("\n");
        console_write("[INFO] compositor: serial cmd surface-focus id=");
        console_write(id_hex);
        console_write("\n");
        return true;
    }
    if (kernel_string_equals(command, "surface-ls")) {
        const uint64_t count = compositor_surface_count();
        char count_hex[19];
        kernel_format_hex64(count_hex, count);
        serial_write("[INFO] compositor: serial cmd surface-ls count=");
        serial_write(count_hex);
        serial_write("\n");
        console_write("[INFO] compositor: serial cmd surface-ls count=");
        console_write(count_hex);
        console_write("\n");

        for (uint64_t i = 0; i < count; i++) {
            surface_info info = {};
            if (!compositor_surface_get(i, &info)) {
                continue;
            }
            char id_hex[19];
            char layer_hex[19];
            char caps_hex[19];
            char x_hex[19];
            char y_hex[19];
            char w_hex[19];
            char h_hex[19];
            char shell_flags_hex[19];
            char shell_flags_text[64];
            char chrome_flags_hex[19];
            char chrome_flags_text[96];
            kernel_format_hex64(id_hex, info.id);
            kernel_format_hex64(layer_hex, info.layer);
            kernel_format_hex64(caps_hex, info.capabilities);
            kernel_format_hex64(x_hex, static_cast<uint64_t>(static_cast<int64_t>(info.x)));
            kernel_format_hex64(y_hex, static_cast<uint64_t>(static_cast<int64_t>(info.y)));
            kernel_format_hex64(w_hex, info.width);
            kernel_format_hex64(h_hex, info.height);
            kernel_format_hex64(shell_flags_hex, info.shell_flags);
            append_shell_flags(shell_flags_text, sizeof(shell_flags_text), info.shell_flags);
            kernel_format_hex64(chrome_flags_hex, info.chrome_flags);
            append_surface_chrome_flags(chrome_flags_text, sizeof(chrome_flags_text), info.chrome_flags);
            serial_write("[INFO] compositor: surface id=");
            serial_write(id_hex);
            serial_write(" type=");
            serial_write(surface_type_name(info.type));
            serial_write(" state=");
            serial_write(surface_state_name(info.state));
            serial_write(" layer=");
            serial_write(layer_hex);
            serial_write(" pos=");
            serial_write(x_hex);
            serial_write(",");
            serial_write(y_hex);
            serial_write(" size_w=");
            serial_write(w_hex);
            serial_write(" size_h=");
            serial_write(h_hex);
            serial_write(" caps=");
            serial_write(caps_hex);
            serial_write(" shell-region=");
            serial_write(surface_shell_region_name(info.shell_region));
            serial_write(" shell-flags=");
            serial_write(shell_flags_hex);
            serial_write("(");
            serial_write(shell_flags_text);
            serial_write(")");
            serial_write(" chrome=");
            serial_write(chrome_flags_hex);
            serial_write("(");
            serial_write(chrome_flags_text);
            serial_write(")");
            serial_write(" title=");
            serial_write(info.title);
            serial_write("\n");

            console_write("[INFO] compositor: surface id=");
            console_write(id_hex);
            console_write(" type=");
            console_write(surface_type_name(info.type));
            console_write(" state=");
            console_write(surface_state_name(info.state));
            console_write(" layer=");
            console_write(layer_hex);
            console_write(" pos=");
            console_write(x_hex);
            console_write(",");
            console_write(y_hex);
            console_write(" size_w=");
            console_write(w_hex);
            console_write(" size_h=");
            console_write(h_hex);
            console_write(" caps=");
            console_write(caps_hex);
            console_write(" shell-region=");
            console_write(surface_shell_region_name(info.shell_region));
            console_write(" shell-flags=");
            console_write(shell_flags_hex);
            console_write("(");
            console_write(shell_flags_text);
            console_write(")");
            console_write(" chrome=");
            console_write(chrome_flags_hex);
            console_write("(");
            console_write(chrome_flags_text);
            console_write(")");
            console_write(" title=");
            console_write(info.title);
            console_write("\n");
        }
        return true;
    }
    return false;
}

void kernel_poll_filesystem_surface_runtime_tasks(void) {
    if (!g_fs_9p_smoke_active) {
        return;
    }
    const uint64_t now = timer_ticks();
    const uint64_t elapsed = now - g_fs_9p_smoke_start_tick;
    const bool timed_out = elapsed > g_fs_9p_smoke_timeout_ticks;

    uint64_t state = 0;
    uint64_t bytes = 0;
    uint64_t checksum = 0;
    const bool have_status =
        filesystem_virtio_9p_head_request_status(g_fs_9p_smoke_request_id, &state, &bytes, &checksum);
    const bool done = have_status &&
                      (state == kFsVirtio9pReqStateDoneOk || state == kFsVirtio9pReqStateDoneErr);
    if (!done && !timed_out) {
        return;
    }
    if (!have_status) {
        state = kFsVirtio9pReqStateDoneErr;
    }
    const bool pass = done && state == kFsVirtio9pReqStateDoneOk;
    log_fs_9p_smoke_result(pass,
                           g_fs_9p_smoke_request_id,
                           state,
                           bytes,
                           checksum,
                           elapsed,
                           g_fs_9p_smoke_timeout_ticks);
    g_fs_9p_smoke_active = false;
    g_fs_9p_smoke_request_id = 0;
    g_fs_9p_smoke_timeout_ticks = 0;
    g_fs_9p_smoke_start_tick = 0;
}
