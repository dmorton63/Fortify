#include "fortify/systems/boot/boot.h"
#include "fortify/systems/logging/log.h"
#include "fortify/systems/video/renderer.h"
#include "fortify/systems/video/cursor.h"
#include "fortify/systems/subsystems/subsystems.h"

namespace {
struct vec3 {
    int32_t x;
    int32_t y;
    int32_t z;
};

struct point2 {
    int32_t x;
    int32_t y;
};

struct face {
    uint8_t i0;
    uint8_t i1;
    uint8_t i2;
    uint8_t color_r;
    uint8_t color_g;
    uint8_t color_b;
};

struct sort_face {
    uint8_t face_index;
    int32_t depth;
};

limine_framebuffer *g_fb = 0;
uint8_t *g_fb_base = 0;
uint8_t *g_draw_base = 0;
uint64_t g_draw_pitch = 0;
bool g_double_buffer_enabled = false;
bool g_video_ready = false;
bool g_demo_enabled = false;
bool g_compositor_ready = false;
uint64_t g_render_style = 2; // 0=solid, 1=wire, 2=both
uint64_t g_spin_step = 1;
uint64_t g_font_style = 0;   // 0=mono, 1=bold, 2=shadow
uint64_t g_text_scale = 2;   // 1..4
uint64_t g_last_render_tick = 0;
uint64_t g_last_phase_tick = 0;
uint64_t g_rotation_phase_q16 = 0;
uint64_t g_fps_window_start_tick = 0;
uint64_t g_fps_frames_in_window = 0;
uint64_t g_fps_display = 0;
bool g_cube_easter_mode = false;
uint64_t g_cube_easter_pulse_until_tick = 0;
char g_input_surface_draft[64] = "ready";
char g_command_center_last_command[64] = "boot";
char g_command_center_status[64] = "idle";
constexpr uint64_t kCommandCenterHistoryMaxLines = 192;
constexpr uint64_t kCommandCenterHistoryLineChars = 96;
char g_command_center_history[kCommandCenterHistoryMaxLines][kCommandCenterHistoryLineChars] = {};
// A full storage segment may continue the same logical line in the next slot.
bool g_command_center_history_line_end[kCommandCenterHistoryMaxLines] = {};
char g_command_center_line_accum[kCommandCenterHistoryLineChars] = {};
uint64_t g_command_center_history_head = 0;
uint64_t g_command_center_history_count = 0;
uint64_t g_command_center_line_accum_len = 0;
uint64_t g_command_center_scroll_lines = 0;
uint64_t g_command_center_wrap_columns = 80;
uint64_t g_command_center_visible_rows = 1;
constexpr uint64_t kTerminalMaxColumns = 255;
char g_submitted_command[64] = {};
bool g_submitted_command_ready = false;
uint64_t g_input_surface_id = 0;
uint64_t g_command_center_surface_id = 0;
uint64_t g_focused_surface_id = 0;
int32_t g_pointer_x = 0;
int32_t g_pointer_y = 0;
uint8_t g_pointer_buttons = 0;
bool g_pointer_visible = false;

[[maybe_unused]] constexpr uint64_t kStyleSolid = 0;
[[maybe_unused]] constexpr uint64_t kStyleWire = 1;
constexpr uint64_t kStyleBoth = 2;
[[maybe_unused]] constexpr uint64_t kFontMono = 0;
constexpr uint64_t kFontBold = 1;
constexpr uint64_t kFontShadow = 2;
constexpr uint64_t kGlyphW = 6;
constexpr uint64_t kGlyphH = 8;
constexpr uint64_t kRenderTickStride = 1; // 100Hz PIT -> ~100 FPS panel updates
constexpr uint64_t kPhaseAdvancePerTickQ16 = 13981; // ~12s full rotation at spin=1 on 100Hz PIT
constexpr uint64_t kBackbufferMaxWidth = 1920;
constexpr uint64_t kBackbufferMaxHeight = 1080;
alignas(16) uint32_t g_backbuffer[kBackbufferMaxWidth * kBackbufferMaxHeight];

constexpr uint64_t kMaxSurfaces = 16;
constexpr uint8_t kLayerDesktop = 0;
constexpr uint8_t kLayerWorkspace = 1;
constexpr uint8_t kLayerApplications = 2;
constexpr uint8_t kLayerPanels = 3;
constexpr uint32_t kShellTaskbarHeight = 72;
constexpr uint32_t kShellTaskbarPadding = 24;
constexpr uint32_t kShellTaskbarGap = 8;
constexpr uint32_t kShellTaskbarSlotCount = 5;

enum class shell_taskbar_slot : uint8_t {
    terminal = 0,
    explorer = 1,
    tasks = 2,
    clock = 3,
    system = 4,
};

struct compositor_surface_entry {
    bool used;
    surface_info info;
};

compositor_surface_entry g_surfaces[kMaxSurfaces] = {};
uint64_t g_next_surface_id = 0;

uint32_t compose_rgb(uint8_t r, uint8_t g, uint8_t b);
void fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color);
void draw_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t color);
void draw_text(int32_t x, int32_t y, const char *text, uint32_t fg, uint32_t bg);
void u64_to_decimal(uint64_t value, char *out, uint64_t out_size);

[[maybe_unused]] constexpr vec3 kCubeVertices[8] = {
    {-96, -96, -96}, {96, -96, -96}, {96, 96, -96}, {-96, 96, -96},
    {-96, -96, 96},  {96, -96, 96},  {96, 96, 96},  {-96, 96, 96},
};

[[maybe_unused]] constexpr face kCubeFaces[12] = {
    {0, 1, 2, 180, 64, 255}, {0, 2, 3, 180, 64, 255},
    {4, 6, 5, 64, 190, 255}, {4, 7, 6, 64, 190, 255},
    {0, 3, 7, 80, 220, 160}, {0, 7, 4, 80, 220, 160},
    {1, 5, 6, 255, 200, 80}, {1, 6, 2, 255, 200, 80},
    {3, 2, 6, 255, 96, 120}, {3, 6, 7, 255, 96, 120},
    {0, 4, 5, 220, 220, 220}, {0, 5, 1, 220, 220, 220},
};

uint8_t to_upper_ascii(uint8_t c) {
    if (c >= 'a' && c <= 'z') {
        return static_cast<uint8_t>(c - ('a' - 'A'));
    }
    return c;
}

void set_rows(uint8_t *rows,
              uint8_t r0,
              uint8_t r1,
              uint8_t r2,
              uint8_t r3,
              uint8_t r4,
              uint8_t r5,
              uint8_t r6) {
    rows[0] = r0;
    rows[1] = r1;
    rows[2] = r2;
    rows[3] = r3;
    rows[4] = r4;
    rows[5] = r5;
    rows[6] = r6;
}

void clear_surface_entry(compositor_surface_entry *entry) {
    if (entry == 0) {
        return;
    }
    entry->used = false;
    entry->info.id = 0;
    entry->info.type = surface_type::application;
    entry->info.state = surface_state::floating;
    entry->info.layer = kLayerApplications;
    entry->info.x = 0;
    entry->info.y = 0;
    entry->info.width = 0;
    entry->info.height = 0;
    entry->info.capabilities = 0;
    entry->info.shell_region = surface_shell_region::none;
    entry->info.shell_flags = 0;
    entry->info.chrome_flags = 0;
    for (uint64_t i = 0; i < sizeof(entry->info.title); i++) {
        entry->info.title[i] = '\0';
    }
}

bool copy_surface_title(const char *title, char *out, uint64_t out_size) {
    if (out == 0 || out_size < 2) {
        return false;
    }
    uint64_t index = 0;
    if (title != 0) {
        while (title[index] != '\0' && index + 1 < out_size) {
            const uint8_t ch = static_cast<uint8_t>(title[index]);
            if (ch < 0x20 || ch > 0x7e) {
                return false;
            }
            out[index] = static_cast<char>(ch);
            index++;
        }
    }
    if (index == 0) {
        const char *fallback = "Surface";
        while (fallback[index] != '\0' && index + 1 < out_size) {
            out[index] = fallback[index];
            index++;
        }
    }
    out[index] = '\0';
    return true;
}

bool surface_title_equals(const char *title, const char *expected) {
    if (title == 0 || expected == 0) {
        return false;
    }
    uint64_t i = 0;
    while (title[i] != '\0' && expected[i] != '\0') {
        if (title[i] != expected[i]) {
            return false;
        }
        i++;
    }
    return title[i] == '\0' && expected[i] == '\0';
}

bool shell_taskbar_slot_region(shell_taskbar_slot slot, surface_shell_region *out_region) {
    if (out_region == 0) {
        return false;
    }
    if (slot == shell_taskbar_slot::terminal) {
        *out_region = surface_shell_region::taskbar_terminal;
        return true;
    }
    if (slot == shell_taskbar_slot::explorer) {
        *out_region = surface_shell_region::taskbar_explorer;
        return true;
    }
    if (slot == shell_taskbar_slot::tasks) {
        *out_region = surface_shell_region::taskbar_tasks;
        return true;
    }
    if (slot == shell_taskbar_slot::clock) {
        *out_region = surface_shell_region::taskbar_clock;
        return true;
    }
    if (slot == shell_taskbar_slot::system) {
        *out_region = surface_shell_region::taskbar_system;
        return true;
    }
    return false;
}

bool shell_taskbar_slot_from_title(const char *title, shell_taskbar_slot *out_slot) {
    if (title == 0 || out_slot == 0) {
        return false;
    }
    if (surface_title_equals(title, "Input Surface")) {
        *out_slot = shell_taskbar_slot::terminal;
        return true;
    }
    if (surface_title_equals(title, "Explorer Launcher")) {
        *out_slot = shell_taskbar_slot::explorer;
        return true;
    }
    if (surface_title_equals(title, "Tasks Launcher")) {
        *out_slot = shell_taskbar_slot::tasks;
        return true;
    }
    if (surface_title_equals(title, "Clock Widget")) {
        *out_slot = shell_taskbar_slot::clock;
        return true;
    }
    if (surface_title_equals(title, "System Menu")) {
        *out_slot = shell_taskbar_slot::system;
        return true;
    }
    return false;
}

void assign_taskbar_slot_geometry(shell_taskbar_slot slot, surface_info *info) {
    if (info == 0) {
        return;
    }
    const uint32_t width = g_fb != 0 ? static_cast<uint32_t>(g_fb->width) : 1280U;
    const uint32_t height = g_fb != 0 ? static_cast<uint32_t>(g_fb->height) : 720U;
    const uint32_t bar_width = width > (kShellTaskbarPadding * 2) ? (width - (kShellTaskbarPadding * 2)) : width;
    const uint32_t total_gap = kShellTaskbarGap * (kShellTaskbarSlotCount - 1);
    const uint32_t content_width = bar_width > total_gap ? (bar_width - total_gap) : bar_width;
    const uint32_t slot_width = kShellTaskbarSlotCount > 0 ? (content_width / kShellTaskbarSlotCount) : content_width;
    const uint32_t slot_index = static_cast<uint32_t>(slot);
    const uint32_t x = kShellTaskbarPadding + slot_index * (slot_width + kShellTaskbarGap);
    const uint32_t y = height > (kShellTaskbarHeight + 16) ? (height - kShellTaskbarHeight - 16) : 0U;
    info->x = static_cast<int32_t>(x);
    info->y = static_cast<int32_t>(y);
    info->width = slot_width;
    info->height = kShellTaskbarHeight;
    info->layer = kLayerPanels;
    info->state = surface_state::docked;
}

void assign_shell_surface_metadata(surface_info *info) {
    if (info == 0) {
        return;
    }
    info->shell_region = surface_shell_region::none;
    info->shell_flags = 0;
    // Preserve the chrome defaults for ordinary windows.
    if (info->type == surface_type::desktop || info->type == surface_type::workspace) {
        info->shell_region = surface_shell_region::desktop_area;
        info->shell_flags = surface_shell_flag_fixed_layout;
        return;
    }

    shell_taskbar_slot slot = shell_taskbar_slot::terminal;
    if (!shell_taskbar_slot_from_title(info->title, &slot)) {
        return;
    }

    surface_shell_region region = surface_shell_region::none;
    if (!shell_taskbar_slot_region(slot, &region)) {
        return;
    }
    assign_taskbar_slot_geometry(slot, info);
    info->chrome_flags = surface_chrome_flag_borderless;
    info->shell_region = region;
    info->shell_flags = surface_shell_flag_fixed_layout | surface_shell_flag_launcher;
    if (slot == shell_taskbar_slot::clock) {
        info->shell_flags |= surface_shell_flag_widget;
    }
}

bool copy_ascii_text(const char *text, char *out, uint64_t out_size, const char *fallback) {
    if (out == 0 || out_size < 2) {
        return false;
    }
    uint64_t index = 0;
    if (text != 0) {
        while (text[index] != '\0' && index + 1 < out_size) {
            const uint8_t ch = static_cast<uint8_t>(text[index]);
            if (ch < 0x20 || ch > 0x7e) {
                return false;
            }
            out[index] = static_cast<char>(ch);
            index++;
        }
    }
    if (index == 0 && fallback != 0) {
        while (fallback[index] != '\0' && index + 1 < out_size) {
            out[index] = fallback[index];
            index++;
        }
    }
    out[index] = '\0';
    return true;
}

compositor_surface_entry *find_surface_by_id(uint64_t surface_id) {
    if (surface_id == 0) {
        return 0;
    }
    for (uint64_t i = 0; i < kMaxSurfaces; i++) {
        if (g_surfaces[i].used && g_surfaces[i].info.id == surface_id) {
            return &g_surfaces[i];
        }
    }
    return 0;
}

void input_surface_set_ready(void) {
    copy_ascii_text("ready", g_input_surface_draft, sizeof(g_input_surface_draft), "ready");
}

void command_center_follow_tail(void) {
    g_command_center_scroll_lines = 0;
}

void command_center_push_line(const char *line, bool line_end = true) {
    if (line == 0) {
        return;
    }
    if (!copy_ascii_text(line,
                         g_command_center_history[g_command_center_history_head],
                         sizeof(g_command_center_history[g_command_center_history_head]),
                         "")) {
        return;
    }
    g_command_center_history_line_end[g_command_center_history_head] = line_end;
    g_command_center_history_head = (g_command_center_history_head + 1) % kCommandCenterHistoryMaxLines;
    if (g_command_center_history_count < kCommandCenterHistoryMaxLines) {
        g_command_center_history_count++;
    }
}

using terminal_row_visitor = void (*)(uint64_t row, const char *text, void *context);

// Reflow bounded history at the current column count, independent of how
// incoming output was chunked by its callers or stored in ring segments.
uint64_t command_center_visit_wrapped_rows(uint64_t columns,
                                          terminal_row_visitor visitor = 0,
                                          void *context = 0) {
    if (columns == 0) return 0;
    if (columns > kTerminalMaxColumns) columns = kTerminalMaxColumns;
    char row[kTerminalMaxColumns + 1];
    uint64_t used = 0;
    uint64_t row_index = 0;
    bool line_has_chars = false;
    const uint64_t oldest = (g_command_center_history_head + kCommandCenterHistoryMaxLines -
                             g_command_center_history_count) % kCommandCenterHistoryMaxLines;
    const uint64_t segments = g_command_center_history_count +
                             (g_command_center_line_accum_len != 0 ? 1 : 0);
    for (uint64_t segment = 0; segment < segments; segment++) {
        const bool stored = segment < g_command_center_history_count;
        const uint64_t slot = (oldest + segment) % kCommandCenterHistoryMaxLines;
        const char *text = stored ? g_command_center_history[slot] : g_command_center_line_accum;
        for (uint64_t i = 0; text[i] != '\0'; i++) {
            row[used++] = text[i];
            line_has_chars = true;
            if (used == columns) {
                row[used] = '\0';
                if (visitor != 0) visitor(row_index, row, context);
                row_index++;
                used = 0;
            }
        }
        if (stored && g_command_center_history_line_end[slot]) {
            // Exactly full lines must not acquire a spurious blank row.
            if (used != 0 || !line_has_chars) {
                row[used] = '\0';
                if (visitor != 0) visitor(row_index, row, context);
                row_index++;
            }
            used = 0;
            line_has_chars = false;
        }
    }
    if (used != 0) {
        row[used] = '\0';
        if (visitor != 0) visitor(row_index, row, context);
        row_index++;
    }
    return row_index;
}

uint64_t command_center_max_scroll(void) {
    const uint64_t total = command_center_visit_wrapped_rows(g_command_center_wrap_columns);
    return total > g_command_center_visible_rows ? total - g_command_center_visible_rows : 0;
}

uint64_t command_center_current_line_length(void) {
    uint64_t length = g_command_center_line_accum_len;
    for (uint64_t n = 0; n < g_command_center_history_count; n++) {
        const uint64_t slot = (g_command_center_history_head + kCommandCenterHistoryMaxLines - 1 - n) %
                              kCommandCenterHistoryMaxLines;
        if (g_command_center_history_line_end[slot]) break;
        for (uint64_t i = 0; g_command_center_history[slot][i] != '\0'; i++) length++;
    }
    return length;
}

void command_center_append_output_chunk(const char *text) {
    if (text == 0) {
        return;
    }
    const uint64_t current_length = command_center_current_line_length();
    uint64_t tail_column = current_length % g_command_center_wrap_columns;
    bool line_has_chars = current_length != 0;
    uint64_t added_rows = 0;
    for (uint64_t i = 0; text[i] != '\0'; i++) {
        const char ch = text[i];
        if (ch == '\r') {
            continue;
        }
        if (ch == '\n') {
            if (!line_has_chars) added_rows++;
            g_command_center_line_accum[g_command_center_line_accum_len] = '\0';
            command_center_push_line(g_command_center_line_accum_len == 0 ? "" : g_command_center_line_accum);
            g_command_center_line_accum_len = 0;
            g_command_center_line_accum[0] = '\0';
            tail_column = 0;
            line_has_chars = false;
            continue;
        }
        if (ch < 0x20 || ch > 0x7e) {
            continue;
        }
        if (tail_column == 0) added_rows++;
        tail_column = (tail_column + 1) % g_command_center_wrap_columns;
        line_has_chars = true;
        if (g_command_center_line_accum_len + 1 >= sizeof(g_command_center_line_accum)) {
            command_center_push_line(g_command_center_line_accum, false);
            g_command_center_line_accum_len = 0;
        }
        g_command_center_line_accum[g_command_center_line_accum_len++] = ch;
        g_command_center_line_accum[g_command_center_line_accum_len] = '\0';
    }
    if (g_command_center_scroll_lines == 0 || added_rows == 0) {
        return;
    }
    const uint64_t previous_scroll = g_command_center_scroll_lines;
    g_command_center_scroll_lines += added_rows;
    const uint64_t max_scroll = command_center_max_scroll();
    if (g_command_center_scroll_lines < previous_scroll) g_command_center_scroll_lines = max_scroll;
    if (g_command_center_scroll_lines > max_scroll) {
        g_command_center_scroll_lines = max_scroll;
    }
}

bool command_center_scroll_lines_by(int64_t delta_lines) {
    if (delta_lines == 0) {
        return true;
    }
    if (delta_lines > 0) {
        const uint64_t delta = static_cast<uint64_t>(delta_lines);
        const uint64_t max_scroll = command_center_max_scroll();
        uint64_t next = g_command_center_scroll_lines + delta;
        if (next > max_scroll || next < g_command_center_scroll_lines) {
            next = max_scroll;
        }
        g_command_center_scroll_lines = next;
        return true;
    }
    const uint64_t delta = static_cast<uint64_t>(-(delta_lines + 1)) + 1;
    if (delta >= g_command_center_scroll_lines) {
        g_command_center_scroll_lines = 0;
        return true;
    }
    g_command_center_scroll_lines -= delta;
    return true;
}

void input_surface_append_char(char value) {
    if (value < 0x20 || value > 0x7e) {
        return;
    }
    const bool was_ready = surface_title_equals(g_input_surface_draft, "ready");
    if (was_ready) {
        g_input_surface_draft[0] = '\0';
    }
    uint64_t len = 0;
    while (len + 1 < sizeof(g_input_surface_draft) && g_input_surface_draft[len] != '\0') {
        len++;
    }
    if (len + 1 >= sizeof(g_input_surface_draft)) {
        return;
    }
    g_input_surface_draft[len++] = value;
    g_input_surface_draft[len] = '\0';
}

void input_surface_backspace(void) {
    if (surface_title_equals(g_input_surface_draft, "ready")) {
        return;
    }
    uint64_t len = 0;
    while (len < sizeof(g_input_surface_draft) && g_input_surface_draft[len] != '\0') {
        len++;
    }
    if (len == 0) {
        input_surface_set_ready();
        return;
    }
    g_input_surface_draft[len - 1] = '\0';
    if (g_input_surface_draft[0] == '\0') {
        input_surface_set_ready();
    }
}

bool input_surface_submit(void) {
    if (surface_title_equals(g_input_surface_draft, "ready") || g_input_surface_draft[0] == '\0') {
        return false;
    }
    if (!copy_ascii_text(g_input_surface_draft, g_submitted_command, sizeof(g_submitted_command), 0)) {
        return false;
    }
    g_submitted_command_ready = true;
    return true;
}

void assign_surface_defaults(surface_type type, surface_info *info, uint64_t ordinal) {
    if (info == 0) {
        return;
    }
    info->type = type;
    info->x = 48 + static_cast<int32_t>((ordinal % 6) * 36);
    info->y = 64 + static_cast<int32_t>((ordinal % 4) * 28);
    info->width = 720;
    info->height = 420;
    info->layer = kLayerApplications;
    info->state = surface_state::floating;
    info->chrome_flags = surface_chrome_flag_borderless |
                         surface_chrome_flag_minimize |
                         surface_chrome_flag_maximize |
                         surface_chrome_flag_close |
                         surface_chrome_flag_resizable;
    if (type == surface_type::desktop) {
        info->x = 0;
        info->y = 0;
        info->width = g_fb != 0 ? static_cast<uint32_t>(g_fb->width) : 1280U;
        info->height = g_fb != 0 ? static_cast<uint32_t>(g_fb->height) : 720U;
        info->layer = kLayerDesktop;
        info->state = surface_state::background;
        info->chrome_flags = surface_chrome_flag_borderless;
    } else if (type == surface_type::workspace) {
        info->x = 24;
        info->y = 32;
        if (g_fb != 0) {
            info->width = g_fb->width > 96 ? static_cast<uint32_t>(g_fb->width - 48) : static_cast<uint32_t>(g_fb->width);
            info->height = g_fb->height > 128 ? static_cast<uint32_t>(g_fb->height - 96) : static_cast<uint32_t>(g_fb->height);
        } else {
            info->width = 1232U;
            info->height = 624U;
        }
        info->layer = kLayerWorkspace;
        info->state = surface_state::anchored;
        info->chrome_flags = surface_chrome_flag_borderless |
                             surface_chrome_flag_minimize |
                             surface_chrome_flag_maximize |
                             surface_chrome_flag_close |
                             surface_chrome_flag_resizable;
    } else if (type == surface_type::dashboard) {
        info->x = 24;
        info->y = 40;
        info->width = 420;
        info->height = 260;
        info->layer = kLayerPanels;
        info->state = surface_state::panel;
        info->chrome_flags = surface_chrome_flag_borderless | surface_chrome_flag_close;
    } else if (type == surface_type::tool) {
        info->x = 24;
        info->y = 0;
        if (g_fb != 0) {
            info->width = g_fb->width > 48 ? static_cast<uint32_t>(g_fb->width - 48) : static_cast<uint32_t>(g_fb->width);
            info->height = 72;
            const uint32_t max_y = g_fb->height > info->height + 16 ? static_cast<uint32_t>(g_fb->height - info->height - 16) : 0U;
            info->y = static_cast<int32_t>(max_y);
        } else {
            info->width = 1232U;
            info->height = 72U;
            info->y = 632;
        }
        info->layer = kLayerPanels;
        info->state = surface_state::docked;
        info->chrome_flags = surface_chrome_flag_borderless | surface_chrome_flag_close;
    } else if (type == surface_type::document) {
        info->width = 840;
        info->height = 540;
        info->layer = kLayerApplications;
        info->state = surface_state::floating;
        info->chrome_flags = surface_chrome_flag_borderless |
                             surface_chrome_flag_minimize |
                             surface_chrome_flag_maximize |
                             surface_chrome_flag_close |
                             surface_chrome_flag_resizable;
    }
    info->shell_region = surface_shell_region::none;
    info->shell_flags = 0;
}

[[maybe_unused]] const char *surface_type_label(surface_type type) {
    switch (type) {
        case surface_type::desktop: return "DESKTOP";
        case surface_type::application: return "APPLICATION";
        case surface_type::document: return "DOCUMENT";
        case surface_type::workspace: return "WORKSPACE";
        case surface_type::dashboard: return "DASHBOARD";
        case surface_type::tool: return "TOOL";
    }
    return "UNKNOWN";
}

[[maybe_unused]] const char *surface_state_label(surface_state state) {
    switch (state) {
        case surface_state::floating: return "FLOATING";
        case surface_state::docked: return "DOCKED";
        case surface_state::anchored: return "ANCHORED";
        case surface_state::fullscreen: return "FULLSCREEN";
        case surface_state::collapsed: return "COLLAPSED";
        case surface_state::background: return "BACKGROUND";
        case surface_state::modal: return "MODAL";
        case surface_state::panel: return "PANEL";
    }
    return "UNKNOWN";
}

[[maybe_unused]] uint32_t surface_type_color(surface_type type) {
    switch (type) {
        case surface_type::desktop: return compose_rgb(44, 78, 140);
        case surface_type::workspace: return compose_rgb(58, 108, 166);
        case surface_type::application: return compose_rgb(82, 132, 208);
        case surface_type::document: return compose_rgb(64, 144, 186);
        case surface_type::dashboard: return compose_rgb(98, 86, 184);
        case surface_type::tool: return compose_rgb(66, 126, 98);
    }
    return compose_rgb(72, 116, 176);
}

const surface_info *find_surface_by_shell_region(surface_shell_region region) {
    for (uint64_t i = 0; i < kMaxSurfaces; i++) {
        if (!g_surfaces[i].used) {
            continue;
        }
        if (g_surfaces[i].info.shell_region == region) {
            return &g_surfaces[i].info;
        }
    }
    return 0;
}

surface_shell_region focused_shell_region(void) {
    compositor_surface_entry *focused = find_surface_by_id(g_focused_surface_id);
    if (focused == 0) {
        return surface_shell_region::none;
    }
    return focused->info.shell_region;
}

const char *security_status_text(void) {
    security_status status;
    status.tpm = false;
    status.secure_boot = false;
    status.network = false;
    status.overall_health = 0;
    if (!security_status_get(&status)) return "Unknown";
    if (status.overall_health == 2) return "Secure";
    if (status.overall_health == 1) return "Degraded";
    return "At risk";
}

void draw_taskbar_slot(surface_shell_region region,
                       const char *label,
                       const char *value,
                       bool focused) {
    const surface_info *slot = find_surface_by_shell_region(region);
    if (slot == 0) {
        return;
    }
    const int32_t x = slot->x;
    const int32_t y = slot->y;
    const int32_t w = static_cast<int32_t>(slot->width);
    const int32_t h = static_cast<int32_t>(slot->height);
    const uint32_t bg = focused ? compose_rgb(34, 70, 122) : compose_rgb(18, 36, 64);
    const uint32_t border = focused ? compose_rgb(158, 204, 255) : compose_rgb(86, 132, 198);
    fill_rect(x, y, w, h, bg);
    draw_line(x, y, x + w - 1, y, border);
    draw_line(x, y + h - 1, x + w - 1, y + h - 1, border);
    draw_line(x, y, x, y + h - 1, border);
    draw_line(x + w - 1, y, x + w - 1, y + h - 1, border);
    const uint64_t saved_scale = g_text_scale;
    g_text_scale = w >= 180 ? 2 : 1;
    const uint64_t columns = w > 20 ? static_cast<uint64_t>(w - 20) / (kGlyphW * g_text_scale) : 0;
    char clipped[96];
    const char *lines[2] = {label, value};
    for (uint64_t row = 0; row < 2; row++) {
        uint64_t n = 0;
        while (lines[row][n] != '\0' && n < columns && n + 1 < sizeof(clipped)) {
            clipped[n] = lines[row][n];
            n++;
        }
        clipped[n] = '\0';
        draw_text(x + 10, y + 10 + static_cast<int32_t>(row * 22),
                  clipped, row == 0 ? compose_rgb(226, 240, 255) : compose_rgb(188, 212, 244), bg);
    }
    g_text_scale = saved_scale;
}

void draw_terminal_row(int32_t x, int32_t y, uint64_t columns,
                       const char *text, uint32_t fg, uint32_t bg, bool tail = false) {
    char clipped[kTerminalMaxColumns + 1];
    uint64_t length = 0;
    while (text[length] != '\0') length++;
    if (columns >= sizeof(clipped)) columns = sizeof(clipped) - 1;
    const uint64_t start = tail && length > columns ? length - columns : 0;
    uint64_t n = 0;
    while (text[start + n] != '\0' && n < columns) {
        clipped[n] = text[start + n];
        n++;
    }
    clipped[n] = '\0';
    draw_text(x, y, clipped, fg, bg);
}

struct terminal_history_view {
    uint64_t begin;
    uint64_t end;
    uint64_t columns;
    int32_t x;
    int32_t y;
    int32_t row_height;
    uint32_t foreground;
    uint32_t background;
};

void draw_wrapped_history_row(uint64_t row, const char *text, void *context) {
    terminal_history_view *view = static_cast<terminal_history_view *>(context);
    if (row < view->begin || row >= view->end) return;
    draw_terminal_row(view->x, view->y + static_cast<int32_t>(row - view->begin) * view->row_height,
                      view->columns, text, view->foreground, view->background);
}

void draw_command_center_window(int32_t desktop_height) {
    compositor_surface_entry *entry = find_surface_by_id(g_command_center_surface_id);
    if (entry == 0 || entry->info.state == surface_state::collapsed || g_fb == 0) return;
    const int32_t screen_width = static_cast<int32_t>(g_fb->width);
    const int32_t x = entry->info.x < 8 ? 8 : entry->info.x;
    const int32_t y = entry->info.y < 8 ? 8 : entry->info.y;
    int32_t w = static_cast<int32_t>(entry->info.width);
    int32_t h = static_cast<int32_t>(entry->info.height);
    if (w > screen_width - x - 8) w = screen_width - x - 8;
    if (h > desktop_height - y - 8) h = desktop_height - y - 8;
    if (w < 120 || h < 90) return;

    const uint64_t saved_scale = g_text_scale;
    if (w < 600 || h < 240) g_text_scale = 1;
    const int32_t line_height = static_cast<int32_t>(kGlyphH * g_text_scale) + 4;
    if (h < 4 * line_height + 24) g_text_scale = 1;
    const int32_t row_height = static_cast<int32_t>(kGlyphH * g_text_scale) + 4;
    const int32_t title_height = row_height + 12;
    uint64_t columns = static_cast<uint64_t>(w - 24) / (kGlyphW * g_text_scale);
    if (columns > kTerminalMaxColumns) columns = kTerminalMaxColumns;
    const uint32_t body = compose_rgb(12, 20, 32);
    const uint32_t title = compose_rgb(24, 42, 64);
    const uint32_t text = compose_rgb(220, 232, 244);
    const uint32_t muted = compose_rgb(146, 172, 198);
    const bool focused = g_focused_surface_id == g_input_surface_id ||
                         g_focused_surface_id == g_command_center_surface_id;
    fill_rect(x, y, w, h, body);
    fill_rect(x, y, w, title_height, title);
    draw_line(x, y, x + w - 1, y, focused ? compose_rgb(96, 182, 228) : muted);
    draw_terminal_row(x + 12, y + 7, columns, "Terminal - Command Center", text, title);
    char prompt[sizeof(g_input_surface_draft) + 2] = {'>', ' ', '\0'};
    uint64_t prompt_length = 2;
    if (!surface_title_equals(g_input_surface_draft, "ready")) {
        for (uint64_t i = 0; g_input_surface_draft[i] != '\0'; i++)
            prompt[prompt_length++] = g_input_surface_draft[i];
    }
    prompt[prompt_length] = '\0';
    const uint64_t input_rows_total = (prompt_length + columns - 1) / columns;
    const int32_t input_space = h - title_height - row_height - 16;
    uint64_t input_capacity = input_space > row_height ?
        static_cast<uint64_t>(input_space / row_height) : 1;
    uint64_t input_rows = input_rows_total < input_capacity ? input_rows_total : input_capacity;
    const uint64_t input_first_row = input_rows_total - input_rows;
    const int32_t input_y = y + h - static_cast<int32_t>(input_rows) * row_height - 8;
    const int32_t status_y = input_y - row_height;
    const int32_t history_y = y + title_height + 8;
    const uint64_t rows = status_y > history_y ?
        static_cast<uint64_t>((status_y - history_y) / row_height) : 0;
    g_command_center_wrap_columns = columns;
    g_command_center_visible_rows = rows;
    const uint64_t total = command_center_visit_wrapped_rows(columns);
    const uint64_t max_scroll = total > rows ? total - rows : 0;
    if (g_command_center_scroll_lines > max_scroll) g_command_center_scroll_lines = max_scroll;
    const uint64_t scroll = g_command_center_scroll_lines;
    const uint64_t end = total - scroll;
    const uint64_t begin = end > rows ? end - rows : 0;
    terminal_history_view view = {begin, end, columns, x + 12, history_y, row_height, text, body};
    command_center_visit_wrapped_rows(columns, draw_wrapped_history_row, &view);
    draw_terminal_row(x + 12, status_y, columns,
                      scroll != 0 ? "History - scroll to follow output" : g_command_center_status, muted, body);
    for (uint64_t row = 0; row < input_rows; row++) {
        draw_terminal_row(x + 12, input_y + static_cast<int32_t>(row) * row_height, columns,
                          prompt + (input_first_row + row) * columns, text, body);
    }
    if (input_first_row == 0) {
        draw_terminal_row(x + 12, input_y, 1, ">", compose_rgb(96, 212, 176), body);
    }
    g_text_scale = saved_scale;
}

void draw_compositor_surface_cards(void) {
    if (g_fb == 0 || !g_compositor_ready) {
        return;
    }
    const int32_t width = static_cast<int32_t>(g_fb->width);
    const int32_t height = static_cast<int32_t>(g_fb->height);
    const int32_t taskbar_h = static_cast<int32_t>(kShellTaskbarHeight + 20);
    const int32_t desktop_h = height > taskbar_h ? (height - taskbar_h) : height;

    fill_rect(0, 0, width, desktop_h, compose_rgb(10, 22, 38));
    draw_line(0, desktop_h - 1, width - 1, desktop_h - 1, compose_rgb(58, 96, 152));
    draw_command_center_window(desktop_h);

    fill_rect(0, desktop_h, width, height - desktop_h, compose_rgb(8, 16, 30));
    draw_line(0, desktop_h, width - 1, desktop_h, compose_rgb(92, 136, 208));

    char clock_text[64];
    const uint64_t seconds = timer_ticks() / 100;
    const uint64_t days = seconds / 86400;
    const uint64_t hours = (seconds / 3600) % 24;
    const uint64_t minutes = (seconds / 60) % 60;
    const uint64_t secs = seconds % 60;
    clock_text[0] = '\0';
    const char *prefix = "D";
    uint64_t cursor = 0;
    while (prefix[cursor] != '\0' && cursor + 1 < sizeof(clock_text)) {
        clock_text[cursor] = prefix[cursor];
        cursor++;
    }
    char value[24];
    u64_to_decimal(days, value, sizeof(value));
    uint64_t i = 0;
    while (value[i] != '\0' && cursor + 1 < sizeof(clock_text)) clock_text[cursor++] = value[i++];
    if (cursor + 1 < sizeof(clock_text)) clock_text[cursor++] = ' ';
    if (cursor + 1 < sizeof(clock_text)) clock_text[cursor++] = static_cast<char>('0' + ((hours / 10) % 10));
    if (cursor + 1 < sizeof(clock_text)) clock_text[cursor++] = static_cast<char>('0' + (hours % 10));
    if (cursor + 1 < sizeof(clock_text)) clock_text[cursor++] = ':';
    if (cursor + 1 < sizeof(clock_text)) clock_text[cursor++] = static_cast<char>('0' + ((minutes / 10) % 10));
    if (cursor + 1 < sizeof(clock_text)) clock_text[cursor++] = static_cast<char>('0' + (minutes % 10));
    if (cursor + 1 < sizeof(clock_text)) clock_text[cursor++] = ':';
    if (cursor + 1 < sizeof(clock_text)) clock_text[cursor++] = static_cast<char>('0' + ((secs / 10) % 10));
    if (cursor + 1 < sizeof(clock_text)) clock_text[cursor++] = static_cast<char>('0' + (secs % 10));
    clock_text[cursor] = '\0';
    const surface_shell_region focused_region = focused_shell_region();
    const compositor_surface_entry *terminal = find_surface_by_id(g_command_center_surface_id);
    const bool hidden = terminal != 0 && terminal->info.state == surface_state::collapsed;
    const bool terminal_focused = !hidden && (g_focused_surface_id == g_input_surface_id ||
                                              g_focused_surface_id == g_command_center_surface_id);

    draw_taskbar_slot(surface_shell_region::taskbar_terminal,
                      "Terminal",
                      hidden ? "Hidden" :
                          (terminal_focused ? "Active" : "Open"),
                      terminal_focused);
    draw_taskbar_slot(surface_shell_region::taskbar_explorer,
                      "Explorer",
                      "Files",
                      focused_region == surface_shell_region::taskbar_explorer);
    draw_taskbar_slot(surface_shell_region::taskbar_tasks,
                      "Tasks",
                      g_command_center_status,
                      focused_region == surface_shell_region::taskbar_tasks);
    draw_taskbar_slot(surface_shell_region::taskbar_clock,
                      "Uptime",
                      clock_text,
                      focused_region == surface_shell_region::taskbar_clock);
    draw_taskbar_slot(surface_shell_region::taskbar_system,
                      "System",
                      security_status_text(),
                      focused_region == surface_shell_region::taskbar_system);
}

void glyph_5x7(uint8_t c, uint8_t *rows) {
    set_rows(rows, 0, 0, 0, 0, 0, 0, 0);
    c = to_upper_ascii(c);
    switch (c) {
        case 'A': set_rows(rows, 0x04, 0x0a, 0x11, 0x1f, 0x11, 0x11, 0x11); return;
        case 'B': set_rows(rows, 0x1e, 0x11, 0x11, 0x1e, 0x11, 0x11, 0x1e); return;
        case 'C': set_rows(rows, 0x0e, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0e); return;
        case 'D': set_rows(rows, 0x1c, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1c); return;
        case 'E': set_rows(rows, 0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f); return;
        case 'F': set_rows(rows, 0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x10); return;
        case 'G': set_rows(rows, 0x0f, 0x10, 0x10, 0x13, 0x11, 0x11, 0x0f); return;
        case 'H': set_rows(rows, 0x11, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11); return;
        case 'I': set_rows(rows, 0x0e, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0e); return;
        case 'J': set_rows(rows, 0x01, 0x01, 0x01, 0x01, 0x11, 0x11, 0x0e); return;
        case 'K': set_rows(rows, 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11); return;
        case 'L': set_rows(rows, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1f); return;
        case 'M': set_rows(rows, 0x11, 0x1b, 0x15, 0x15, 0x11, 0x11, 0x11); return;
        case 'N': set_rows(rows, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11); return;
        case 'O': set_rows(rows, 0x0e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e); return;
        case 'P': set_rows(rows, 0x1e, 0x11, 0x11, 0x1e, 0x10, 0x10, 0x10); return;
        case 'Q': set_rows(rows, 0x0e, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0d); return;
        case 'R': set_rows(rows, 0x1e, 0x11, 0x11, 0x1e, 0x14, 0x12, 0x11); return;
        case 'S': set_rows(rows, 0x0f, 0x10, 0x10, 0x0e, 0x01, 0x01, 0x1e); return;
        case 'T': set_rows(rows, 0x1f, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04); return;
        case 'U': set_rows(rows, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e); return;
        case 'V': set_rows(rows, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0a, 0x04); return;
        case 'W': set_rows(rows, 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0a); return;
        case 'X': set_rows(rows, 0x11, 0x11, 0x0a, 0x04, 0x0a, 0x11, 0x11); return;
        case 'Y': set_rows(rows, 0x11, 0x11, 0x0a, 0x04, 0x04, 0x04, 0x04); return;
        case 'Z': set_rows(rows, 0x1f, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1f); return;
        case '0': set_rows(rows, 0x0e, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0e); return;
        case '1': set_rows(rows, 0x04, 0x0c, 0x04, 0x04, 0x04, 0x04, 0x0e); return;
        case '2': set_rows(rows, 0x0e, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1f); return;
        case '3': set_rows(rows, 0x1e, 0x01, 0x01, 0x0e, 0x01, 0x01, 0x1e); return;
        case '4': set_rows(rows, 0x02, 0x06, 0x0a, 0x12, 0x1f, 0x02, 0x02); return;
        case '5': set_rows(rows, 0x1f, 0x10, 0x10, 0x1e, 0x01, 0x01, 0x1e); return;
        case '6': set_rows(rows, 0x0e, 0x10, 0x10, 0x1e, 0x11, 0x11, 0x0e); return;
        case '7': set_rows(rows, 0x1f, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08); return;
        case '8': set_rows(rows, 0x0e, 0x11, 0x11, 0x0e, 0x11, 0x11, 0x0e); return;
        case '9': set_rows(rows, 0x0e, 0x11, 0x11, 0x0f, 0x01, 0x01, 0x0e); return;
        case '[': set_rows(rows, 0x0e, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0e); return;
        case ']': set_rows(rows, 0x0e, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0e); return;
        case ':': set_rows(rows, 0x00, 0x04, 0x00, 0x00, 0x00, 0x04, 0x00); return;
        case '-': set_rows(rows, 0x00, 0x00, 0x00, 0x1f, 0x00, 0x00, 0x00); return;
        case '.': set_rows(rows, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0c, 0x0c); return;
        case ',': set_rows(rows, 0x00, 0x00, 0x00, 0x00, 0x06, 0x04, 0x08); return;
        case '/': set_rows(rows, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00, 0x00); return;
        case '(': set_rows(rows, 0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02); return;
        case ')': set_rows(rows, 0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08); return;
        case '+': set_rows(rows, 0x00, 0x04, 0x04, 0x1f, 0x04, 0x04, 0x00); return;
        case '_': set_rows(rows, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1f); return;
        case '>': set_rows(rows, 0x10, 0x08, 0x04, 0x02, 0x04, 0x08, 0x10); return;
        case ' ': return;
        default: set_rows(rows, 0x1f, 0x01, 0x02, 0x04, 0x08, 0x00, 0x08); return;
    }
}

uint32_t compose_rgb(uint8_t r, uint8_t g, uint8_t b) {
    if (g_fb == 0) {
        return 0;
    }
    uint32_t red = (static_cast<uint32_t>(r) >> (8U - g_fb->red_mask_size)) << g_fb->red_mask_shift;
    uint32_t green = (static_cast<uint32_t>(g) >> (8U - g_fb->green_mask_size)) << g_fb->green_mask_shift;
    uint32_t blue = (static_cast<uint32_t>(b) >> (8U - g_fb->blue_mask_size)) << g_fb->blue_mask_shift;
    return red | green | blue;
}

void plot(int32_t x, int32_t y, uint32_t color) {
    if (g_fb == 0 || g_draw_base == 0 || g_draw_pitch == 0) {
        return;
    }
    if (x < 0 || y < 0 || static_cast<uint64_t>(x) >= g_fb->width || static_cast<uint64_t>(y) >= g_fb->height) {
        return;
    }
    uint32_t *row = reinterpret_cast<uint32_t *>(g_draw_base + static_cast<uint64_t>(y) * g_draw_pitch);
    row[x] = color;
}

void blit_backbuffer_to_frontbuffer(void) {
    if (!g_double_buffer_enabled || g_fb == 0 || g_fb_base == 0 || g_draw_base == 0) {
        return;
    }
    (void)renderer_blit(
        reinterpret_cast<uint32_t *>(g_fb_base),
        g_fb->width,
        g_fb->height,
        g_fb->pitch,
        reinterpret_cast<const uint32_t *>(g_draw_base),
        g_fb->width,
        g_fb->height,
        g_draw_pitch,
        g_fb->width,
        g_fb->height);
}

void fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
    if (g_fb == 0 || g_draw_base == 0) return;
    (void)renderer_fill_rect(
        reinterpret_cast<uint32_t *>(g_draw_base),
        g_fb->width,
        g_fb->height,
        g_draw_pitch,
        x,
        y,
        w,
        h,
        color);
}

void draw_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t color) {
    int32_t dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    int32_t sx = (x0 < x1) ? 1 : -1;
    int32_t dy = -((y1 > y0) ? (y1 - y0) : (y0 - y1));
    int32_t sy = (y0 < y1) ? 1 : -1;
    int32_t err = dx + dy;
    for (;;) {
        plot(x0, y0, color);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        const int64_t e2 = static_cast<int64_t>(err) * 2;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

int32_t min3(int32_t a, int32_t b, int32_t c) {
    int32_t m = (a < b) ? a : b;
    return (m < c) ? m : c;
}

int32_t max3(int32_t a, int32_t b, int32_t c) {
    int32_t m = (a > b) ? a : b;
    return (m > c) ? m : c;
}

int64_t edge_function(const point2 &a, const point2 &b, const point2 &p) {
    return static_cast<int64_t>(p.x - a.x) * static_cast<int64_t>(b.y - a.y) -
           static_cast<int64_t>(p.y - a.y) * static_cast<int64_t>(b.x - a.x);
}

[[maybe_unused]] void fill_triangle(const point2 &a, const point2 &b, const point2 &c, uint32_t color) {
    int32_t min_x = min3(a.x, b.x, c.x);
    int32_t max_x = max3(a.x, b.x, c.x);
    int32_t min_y = min3(a.y, b.y, c.y);
    int32_t max_y = max3(a.y, b.y, c.y);

    if (min_x < 0) min_x = 0;
    if (min_y < 0) min_y = 0;
    if (g_fb != 0) {
        if (max_x >= static_cast<int32_t>(g_fb->width)) max_x = static_cast<int32_t>(g_fb->width) - 1;
        if (max_y >= static_cast<int32_t>(g_fb->height)) max_y = static_cast<int32_t>(g_fb->height) - 1;
    }

    for (int32_t y = min_y; y <= max_y; y++) {
        for (int32_t x = min_x; x <= max_x; x++) {
            point2 p = {x, y};
            const int64_t w0 = edge_function(b, c, p);
            const int64_t w1 = edge_function(c, a, p);
            const int64_t w2 = edge_function(a, b, p);
            if ((w0 >= 0 && w1 >= 0 && w2 >= 0) ||
                (w0 <= 0 && w1 <= 0 && w2 <= 0)) {
                plot(x, y, color);
            }
        }
    }
}

void u64_to_decimal(uint64_t value, char *out, uint64_t out_size) {
    if (out == 0 || out_size < 2) {
        return;
    }
    if (value == 0) {
        out[0] = '0';
        out[1] = '\0';
        return;
    }
    char temp[21];
    uint64_t index = 0;
    while (value != 0 && index < sizeof(temp)) {
        temp[index++] = static_cast<char>('0' + (value % 10));
        value /= 10;
    }
    uint64_t out_index = 0;
    while (index != 0 && out_index + 1 < out_size) {
        out[out_index++] = temp[--index];
    }
    out[out_index] = '\0';
}

void draw_text(int32_t x, int32_t y, const char *text, uint32_t fg, uint32_t bg) {
    if (text == 0) {
        return;
    }
    const uint64_t scale = g_text_scale;
    const uint64_t cell_w = kGlyphW * scale;
    const uint64_t cell_h = kGlyphH * scale;
    const uint32_t shadow = compose_rgb(24, 30, 46);
    int32_t cursor_x = x;
    for (uint64_t i = 0; text[i] != '\0'; i++) {
        const uint8_t c = static_cast<uint8_t>(text[i]);
        if (c == '\n') {
            cursor_x = x;
            y += static_cast<int32_t>(cell_h);
            continue;
        }
        fill_rect(cursor_x, y, static_cast<int32_t>(cell_w), static_cast<int32_t>(cell_h), bg);
        uint8_t rows[7];
        glyph_5x7(c, rows);
        for (uint64_t gy = 0; gy < 7; gy++) {
            for (uint64_t gx = 0; gx < 5; gx++) {
                const bool pixel_on = (rows[gy] & (1U << (4 - gx))) != 0;
                const bool bold_pixel =
                    (g_font_style == kFontBold && gx > 0 && (rows[gy] & (1U << (5 - gx))) != 0);
                if (!pixel_on && !bold_pixel) {
                    continue;
                }
                if (g_font_style == kFontShadow) {
                    const uint64_t shadow_offset = (scale > 1) ? 1 : 0;
                    for (uint64_t sy = 0; sy < scale; sy++) {
                        for (uint64_t sx = 0; sx < scale; sx++) {
                            plot(cursor_x + static_cast<int32_t>(gx * scale + sx + shadow_offset),
                                 y + static_cast<int32_t>(gy * scale + sy + shadow_offset),
                                 shadow);
                        }
                    }
                }
                for (uint64_t sy = 0; sy < scale; sy++) {
                    for (uint64_t sx = 0; sx < scale; sx++) {
                        plot(cursor_x + static_cast<int32_t>(gx * scale + sx),
                             y + static_cast<int32_t>(gy * scale + sy),
                             fg);
                    }
                }
            }
        }
        cursor_x += static_cast<int32_t>(cell_w);
    }
}

[[maybe_unused]] int32_t tri_wave_q15(uint64_t phase) {
    const uint64_t p = phase & 0xffULL;
    if (p < 64) return static_cast<int32_t>(p) * 512;
    if (p < 128) return static_cast<int32_t>(128 - p) * 512;
    if (p < 192) return -static_cast<int32_t>(p - 128) * 512;
    return -static_cast<int32_t>(256 - p) * 512;
}

[[maybe_unused]] uint64_t phase_base_for_tick(uint64_t tick) {
    if (g_last_phase_tick == 0) {
        g_last_phase_tick = tick;
        return (g_rotation_phase_q16 >> 16) & 0xffULL;
    }
    const uint64_t delta = tick - g_last_phase_tick;
    g_last_phase_tick = tick;
    const uint64_t advance_q16 = delta * g_spin_step * kPhaseAdvancePerTickQ16;
    g_rotation_phase_q16 += advance_q16;
    return (g_rotation_phase_q16 >> 16) & 0xffULL;
}

[[maybe_unused]] void rotate_project_vertex(const vec3 &in,
                           int32_t sin_y,
                           int32_t cos_y,
                           int32_t sin_x,
                           int32_t cos_x,
                           int32_t focal,
                           int32_t center_x,
                           int32_t center_y,
                           point2 *out_point,
                           int32_t *out_depth) {
    int32_t x = in.x;
    int32_t y = in.y;
    int32_t z = in.z;

    const int32_t xr = static_cast<int32_t>((static_cast<int64_t>(x) * cos_y - static_cast<int64_t>(z) * sin_y) >> 15);
    const int32_t zr = static_cast<int32_t>((static_cast<int64_t>(x) * sin_y + static_cast<int64_t>(z) * cos_y) >> 15);

    const int32_t yr = static_cast<int32_t>((static_cast<int64_t>(y) * cos_x - static_cast<int64_t>(zr) * sin_x) >> 15);
    const int32_t zz = static_cast<int32_t>((static_cast<int64_t>(y) * sin_x + static_cast<int64_t>(zr) * cos_x) >> 15) + 420;

    const int32_t depth = (zz < 32) ? 32 : zz;
    out_point->x = center_x + static_cast<int32_t>((static_cast<int64_t>(xr) * focal) / depth);
    out_point->y = center_y - static_cast<int32_t>((static_cast<int64_t>(yr) * focal) / depth);
    *out_depth = depth;
}

void draw_pointer(void) {
    if (!g_pointer_visible) return;
    if (cursor_hardware_ready()) return;
    const char *shape[] = {
        "X           ", "XX          ", "XOX         ", "XOOX        ",
        "XOOOX       ", "XOOOOX      ", "XOOOOOX     ", "XOOOOOOX    ",
        "XOOOOOOOX   ", "XOOOOOOOOX  ", "XOOOOOXXXXX ", "XOOXOOX     ",
        "XOX XOOX    ", "XX  XOOX    ", "X    XOOX   ", "     XOOX   ",
        "      XX    "
    };
    const uint32_t edge = compose_rgb(4, 8, 14);
    const uint32_t fill = compose_rgb(232, 244, 255);
    for (int32_t y = 0; y < 17; y++)
        for (int32_t x = 0; x < 12; x++)
            if (shape[y][x] != ' ')
                plot(g_pointer_x + x, g_pointer_y + y, shape[y][x] == 'X' ? edge : fill);
}

void draw_panel(uint64_t tick) {
    if (g_fb == 0 || g_draw_base == 0) {
        return;
    }
    const int32_t width = static_cast<int32_t>(g_fb->width);
    const int32_t height = static_cast<int32_t>(g_fb->height);
    if (width < 320 || height < 200) {
        return;
    }
    (void)tick;
    fill_rect(0, 0, width, height, compose_rgb(8, 14, 24));
    draw_compositor_surface_cards();
    draw_pointer();
    blit_backbuffer_to_frontbuffer();
}
} // namespace

bool video_init(void) {
    limine_framebuffer_response *fb = boot_framebuffer_response();
    if (fb == 0 || fb->framebuffer_count == 0 || fb->framebuffers == 0 || fb->framebuffers[0] == 0) {
        log_error("video: framebuffer unavailable.");
        return false;
    }
    g_fb = fb->framebuffers[0];
    if (g_fb->address == 0 || g_fb->memory_model != LIMINE_FRAMEBUFFER_RGB || g_fb->bpp != 32) {
        log_error("video: unsupported framebuffer mode.");
        return false;
    }
    if (g_fb->width == 0 || g_fb->height == 0 || g_fb->width > 8192 || g_fb->height > 4320) {
        log_error("video: framebuffer dimensions invalid.");
        return false;
    }
    if (g_fb->pitch < g_fb->width * 4) {
        log_error("video: framebuffer pitch invalid.");
        return false;
    }
    uintptr_t addr = reinterpret_cast<uintptr_t>(g_fb->address);
    limine_hhdm_response *hhdm = boot_hhdm_response();
    if (addr < (1ULL << 32) && hhdm != 0) {
        addr += static_cast<uintptr_t>(hhdm->offset);
    }
    g_fb_base = reinterpret_cast<uint8_t *>(addr);
    g_video_ready = (g_fb_base != 0);
    if (!g_video_ready) {
        log_error("video: framebuffer mapping unavailable.");
        return false;
    }
    g_double_buffer_enabled = (g_fb->width <= kBackbufferMaxWidth && g_fb->height <= kBackbufferMaxHeight);
    if (g_double_buffer_enabled) {
        g_draw_base = reinterpret_cast<uint8_t *>(g_backbuffer);
        g_draw_pitch = g_fb->width * 4;
        log_info("video: double buffering enabled.");
    } else {
        g_draw_base = g_fb_base;
        g_draw_pitch = g_fb->pitch;
        log_warn("video: double buffering disabled (framebuffer exceeds internal backbuffer limit).");
    }
    log_info("video: framebuffer attached.");
    return true;
}

bool compositor_init(void) {
    g_compositor_ready = true;
    g_next_surface_id = 0;
    g_input_surface_id = 0;
    g_command_center_surface_id = 0;
    g_focused_surface_id = 0;
    g_pointer_x = g_fb != 0 ? static_cast<int32_t>(g_fb->width / 2) : 0;
    g_pointer_y = g_fb != 0 ? static_cast<int32_t>(g_fb->height / 2) : 0;
    g_pointer_buttons = 0;
    g_pointer_visible = false;
    g_cube_easter_mode = false;
    g_cube_easter_pulse_until_tick = 0;
    g_submitted_command_ready = false;
    g_submitted_command[0] = '\0';
    g_command_center_history_head = 0;
    g_command_center_history_count = 0;
    g_command_center_line_accum_len = 0;
    g_command_center_scroll_lines = 0;
    g_command_center_wrap_columns = 80;
    g_command_center_visible_rows = 1;
    g_command_center_line_accum[0] = '\0';
    input_surface_set_ready();
    copy_ascii_text("boot", g_command_center_last_command, sizeof(g_command_center_last_command), "boot");
    copy_ascii_text("idle", g_command_center_status, sizeof(g_command_center_status), "idle");
    command_center_push_line("Fortify terminal ready.");
    command_center_push_line("Use term-scroll-up/down to review output.");
    for (uint64_t i = 0; i < kMaxSurfaces; i++) {
        clear_surface_entry(&g_surfaces[i]);
    }
    uint64_t desktop_surface_id = 0;
    if (!compositor_surface_create(surface_type::desktop, "Desktop Surface", 0, &desktop_surface_id)) {
        log_error("compositor: failed to create desktop surface.");
        return false;
    }
    uint64_t workspace_surface_id = 0;
    if (!compositor_surface_create(surface_type::workspace, "Workspace Surface", 0, &workspace_surface_id)) {
        log_warn("compositor: failed to create default workspace surface.");
    }
    uint64_t input_surface_id = 0;
    if (!compositor_surface_create(surface_type::tool, "Input Surface", 0, &input_surface_id)) {
        log_warn("compositor: failed to create default input surface.");
    } else {
        g_input_surface_id = input_surface_id;
        g_focused_surface_id = input_surface_id;
    }
    uint64_t explorer_launcher_surface_id = 0;
    if (!compositor_surface_create(surface_type::tool, "Explorer Launcher", 0, &explorer_launcher_surface_id)) {
        log_warn("compositor: failed to create explorer launcher surface.");
    }
    uint64_t tasks_launcher_surface_id = 0;
    if (!compositor_surface_create(surface_type::tool, "Tasks Launcher", 0, &tasks_launcher_surface_id)) {
        log_warn("compositor: failed to create tasks launcher surface.");
    }
    uint64_t clock_widget_surface_id = 0;
    if (!compositor_surface_create(surface_type::tool, "Clock Widget", 0, &clock_widget_surface_id)) {
        log_warn("compositor: failed to create clock widget surface.");
    }
    uint64_t system_menu_surface_id = 0;
    if (!compositor_surface_create(surface_type::tool, "System Menu", 0, &system_menu_surface_id)) {
        log_warn("compositor: failed to create system menu surface.");
    }
    uint64_t command_center_surface_id = 0;
    if (!compositor_surface_create(surface_type::dashboard, "Command Center", 0, &command_center_surface_id)) {
        log_warn("compositor: failed to create default command center surface.");
    } else {
        g_command_center_surface_id = command_center_surface_id;
    }
    log_info("compositor: composition pipeline ready.");
    log_info("compositor: desktop surface initialized.");
    return true;
}

void video_render_tick(uint64_t tick) {
    if (!g_video_ready) {
        return;
    }
    if (g_last_render_tick != 0 && (tick - g_last_render_tick) < kRenderTickStride) {
        return;
    }
    if (g_demo_enabled) {
        if (g_fps_window_start_tick == 0) {
            g_fps_window_start_tick = tick;
        }
        g_fps_frames_in_window++;
        const uint64_t fps_elapsed = tick - g_fps_window_start_tick;
        if (fps_elapsed >= 100) {
            g_fps_display = (g_fps_frames_in_window * 100 + (fps_elapsed / 2)) / fps_elapsed;
            g_fps_window_start_tick = tick;
            g_fps_frames_in_window = 0;
        }
    } else {
        g_fps_display = 0;
    }
    g_last_render_tick = tick;
    draw_panel(tick);
}

bool video_set_demo_enabled(bool enabled) {
    g_demo_enabled = enabled;
    if (!enabled) {
        g_last_render_tick = 0;
        g_last_phase_tick = 0;
        g_fps_window_start_tick = 0;
        g_fps_frames_in_window = 0;
        g_fps_display = 0;
    }
    return true;
}

bool video_demo_enabled(void) {
    return g_demo_enabled;
}

bool video_set_render_style(uint64_t style) {
    if (style > kStyleBoth) {
        return false;
    }
    g_render_style = style;
    return true;
}

uint64_t video_render_style(void) {
    return g_render_style;
}

bool video_set_spin_step(uint64_t step) {
    if (step == 0 || step > 32) {
        return false;
    }
    g_spin_step = step;
    return true;
}

uint64_t video_spin_step(void) {
    return g_spin_step;
}

bool video_set_font_style(uint64_t style) {
    if (style > kFontShadow) {
        return false;
    }
    g_font_style = style;
    return true;
}

uint64_t video_font_style(void) {
    return g_font_style;
}

bool video_set_text_scale(uint64_t scale) {
    if (scale == 0 || scale > 4) {
        return false;
    }
    g_text_scale = scale;
    return true;
}

uint64_t video_text_scale(void) {
    return g_text_scale;
}

bool video_toggle_cube_easter_mode(bool *out_enabled) {
    g_cube_easter_mode = !g_cube_easter_mode;
    if (out_enabled != 0) {
        *out_enabled = g_cube_easter_mode;
    }
    return true;
}

bool video_cube_easter_mode(void) {
    return g_cube_easter_mode;
}

bool video_trigger_cube_easter_pulse(uint64_t duration_ticks) {
    if (duration_ticks == 0) {
        return false;
    }
    const uint64_t now = timer_ticks();
    g_cube_easter_pulse_until_tick = now + duration_ticks;
    return true;
}

bool video_set_input_surface_draft(const char *draft_text) {
    return copy_ascii_text(draft_text, g_input_surface_draft, sizeof(g_input_surface_draft), "ready");
}

bool video_set_command_center_last_command(const char *command_text) {
    return copy_ascii_text(command_text, g_command_center_last_command, sizeof(g_command_center_last_command), "none");
}

bool video_set_command_center_status(const char *status_text) {
    return copy_ascii_text(status_text, g_command_center_status, sizeof(g_command_center_status), "idle");
}

bool video_append_command_center_output(const char *text) {
    if (text == 0) {
        return false;
    }
    command_center_append_output_chunk(text);
    return true;
}

bool video_scroll_command_center_output(int64_t delta_lines) {
    return command_center_scroll_lines_by(delta_lines);
}

void video_follow_command_center_output(void) {
    command_center_follow_tail();
}

bool compositor_route_event(surface_event_type type, char value) {
    if (!g_compositor_ready) {
        return false;
    }
    const compositor_surface_entry *terminal = find_surface_by_id(g_command_center_surface_id);
    if (terminal == 0 || terminal->info.state == surface_state::collapsed ||
        (g_focused_surface_id != g_input_surface_id &&
         g_focused_surface_id != g_command_center_surface_id)) return false;
    uint64_t target_surface_id = g_focused_surface_id;
    if (target_surface_id == 0) {
        target_surface_id = g_input_surface_id;
    }
    compositor_surface_entry *target = find_surface_by_id(target_surface_id);
    if (target == 0) {
        return false;
    }
    const bool focused_input_surface =
        (target->info.id == g_input_surface_id) || surface_title_equals(target->info.title, "Input Surface");
    if (focused_input_surface) {
        g_focused_surface_id = target->info.id;
    } else {
        compositor_surface_entry *input_target = find_surface_by_id(g_input_surface_id);
        if (input_target != 0) {
            target = input_target;
        }
    }

    if (type == surface_event_type::key_char) {
        input_surface_append_char(value);
        copy_ascii_text("typing", g_command_center_status, sizeof(g_command_center_status), "typing");
        return true;
    }
    if (type == surface_event_type::key_backspace) {
        input_surface_backspace();
        if (surface_title_equals(g_input_surface_draft, "ready")) {
            copy_ascii_text("ready", g_command_center_status, sizeof(g_command_center_status), "ready");
        } else {
            copy_ascii_text("typing", g_command_center_status, sizeof(g_command_center_status), "typing");
        }
        return true;
    }
    if (type == surface_event_type::key_submit) {
        if (input_surface_submit()) {
            copy_ascii_text(g_submitted_command, g_command_center_last_command, sizeof(g_command_center_last_command), "none");
            copy_ascii_text("dispatch", g_command_center_status, sizeof(g_command_center_status), "dispatch");
        } else {
            copy_ascii_text("ready", g_command_center_status, sizeof(g_command_center_status), "ready");
        }
        return true;
    }
    return false;
}

bool compositor_take_submitted_command(char *out_command, uint64_t out_size) {
    if (out_command == 0 || out_size < 2 || !g_submitted_command_ready) {
        return false;
    }
    if (!copy_ascii_text(g_submitted_command, out_command, out_size, 0)) {
        return false;
    }
    g_submitted_command_ready = false;
    g_submitted_command[0] = '\0';
    input_surface_set_ready();
    return true;
}

bool compositor_surface_create(surface_type type,
                               const char *title,
                               uint64_t capabilities,
                               uint64_t *out_surface_id) {
    if (!g_compositor_ready || out_surface_id == 0) {
        return false;
    }
    uint64_t free_index = kMaxSurfaces;
    uint64_t used_count = 0;
    for (uint64_t i = 0; i < kMaxSurfaces; i++) {
        if (g_surfaces[i].used) {
            used_count++;
        } else if (free_index == kMaxSurfaces) {
            free_index = i;
        }
    }
    if (free_index == kMaxSurfaces) {
        return false;
    }
    surface_info info = {};
    assign_surface_defaults(type, &info, used_count);
    if (!copy_surface_title(title, info.title, sizeof(info.title))) {
        return false;
    }
    assign_shell_surface_metadata(&info);
    if (surface_title_equals(info.title, "Command Center")) {
        const uint32_t width = g_fb != 0 ? static_cast<uint32_t>(g_fb->width) : 1280U;
        const uint32_t height = g_fb != 0 ? static_cast<uint32_t>(g_fb->height) : 720U;
        info.x = width < 600 ? 8 : 24;
        info.y = height < 400 ? 8 : 48;
        const uint32_t available_width = width > static_cast<uint32_t>(info.x) + 8 ?
            width - static_cast<uint32_t>(info.x) - 8 : 0;
        const uint32_t reserved = static_cast<uint32_t>(info.y) + kShellTaskbarHeight + 28;
        const uint32_t available_height = height > reserved ? height - reserved : 0;
        info.width = available_width < 1000 ? available_width : 1000;
        info.height = available_height < 600 ? available_height : 600;
        info.layer = kLayerApplications;
        info.state = surface_state::floating;
    }
    info.capabilities = capabilities;
    info.id = __atomic_add_fetch(&g_next_surface_id, 1, __ATOMIC_RELAXED);
    g_surfaces[free_index].used = true;
    g_surfaces[free_index].info = info;
    if (surface_title_equals(info.title, "Input Surface")) {
        g_input_surface_id = info.id;
        if (g_focused_surface_id == 0) {
            g_focused_surface_id = info.id;
        }
    } else if (surface_title_equals(info.title, "Command Center")) {
        g_command_center_surface_id = info.id;
    }
    *out_surface_id = info.id;
    return true;
}

uint64_t compositor_surface_count(void) {
    if (!g_compositor_ready) {
        return 0;
    }
    uint64_t count = 0;
    for (uint64_t i = 0; i < kMaxSurfaces; i++) {
        if (g_surfaces[i].used) {
            count++;
        }
    }
    return count;
}

bool compositor_surface_get(uint64_t index, surface_info *out_info) {
    if (!g_compositor_ready || out_info == 0) {
        return false;
    }
    uint64_t seen = 0;
    for (uint64_t i = 0; i < kMaxSurfaces; i++) {
        if (!g_surfaces[i].used) {
            continue;
        }
        if (seen == index) {
            *out_info = g_surfaces[i].info;
            return true;
        }
        seen++;
    }
    return false;
}

bool compositor_focus_surface_id(uint64_t surface_id) {
    if (!g_compositor_ready || surface_id == 0) {
        return false;
    }
    compositor_surface_entry *entry = find_surface_by_id(surface_id);
    if (entry == 0) {
        return false;
    }
    if (surface_id == g_input_surface_id || surface_id == g_command_center_surface_id) {
        compositor_surface_entry *terminal = find_surface_by_id(g_command_center_surface_id);
        if (terminal != 0 && terminal->info.state == surface_state::collapsed)
            terminal->info.state = surface_state::floating;
    }
    g_focused_surface_id = entry->info.id;
    return true;
}

bool compositor_focus_shell_region(surface_shell_region region) {
    if (!g_compositor_ready || region == surface_shell_region::none) {
        return false;
    }
    for (uint64_t i = 0; i < kMaxSurfaces; i++) {
        if (!g_surfaces[i].used) {
            continue;
        }
        if (g_surfaces[i].info.shell_region != region) {
            continue;
        }
        return compositor_focus_surface_id(g_surfaces[i].info.id);
    }
    return false;
}

bool compositor_route_pointer(int32_t delta_x, int32_t delta_y, uint8_t buttons) {
    if (!g_compositor_ready || g_fb == 0) return false;
    int64_t x = static_cast<int64_t>(g_pointer_x) - delta_x;
    int64_t y = static_cast<int64_t>(g_pointer_y) - delta_y;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= static_cast<int64_t>(g_fb->width)) x = static_cast<int64_t>(g_fb->width) - 1;
    if (y >= static_cast<int64_t>(g_fb->height)) y = static_cast<int64_t>(g_fb->height) - 1;
    g_pointer_x = static_cast<int32_t>(x);
    g_pointer_y = static_cast<int32_t>(y);
    g_pointer_visible = true;
    cursor_set_position(g_pointer_x, g_pointer_y);
    cursor_set_visible(true);
    const bool left_pressed = (buttons & 1U) != 0 && (g_pointer_buttons & 1U) == 0;
    g_pointer_buttons = buttons & 7U;
    if (!left_pressed) return true;
    const auto contains = [&](const surface_info *surface) {
        return surface != 0 && x >= surface->x && y >= surface->y &&
            x < static_cast<int64_t>(surface->x) + surface->width &&
            y < static_cast<int64_t>(surface->y) + surface->height;
    };
    compositor_surface_entry *terminal = find_surface_by_id(g_command_center_surface_id);
    const surface_info *button = find_surface_by_shell_region(surface_shell_region::taskbar_terminal);
    if (contains(button) && terminal != 0) {
        const bool focused = g_focused_surface_id == g_input_surface_id ||
                             g_focused_surface_id == g_command_center_surface_id;
        if (terminal->info.state != surface_state::collapsed && focused) {
            terminal->info.state = surface_state::collapsed;
            const surface_info *desktop = find_surface_by_shell_region(surface_shell_region::desktop_area);
            g_focused_surface_id = desktop != 0 ? desktop->id : 0;
        } else {
            terminal->info.state = surface_state::floating;
            g_focused_surface_id = g_input_surface_id;
        }
    } else if (terminal != 0 && terminal->info.state != surface_state::collapsed &&
               contains(&terminal->info)) {
        g_focused_surface_id = g_input_surface_id;
    } else {
        const surface_info *desktop = find_surface_by_shell_region(surface_shell_region::desktop_area);
        g_focused_surface_id = desktop != 0 ? desktop->id : 0;
    }
    return true;
}
