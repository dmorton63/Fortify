#include "fortify/systems/video/renderer.h"
#include "fortify/systems/logging/log.h"

namespace {
bool g_ready = false;
uint64_t g_fill_operations = 0;
uint64_t g_blit_operations = 0;
uint64_t g_pixels_processed = 0;

bool valid_buffer(uint32_t *buffer, uint64_t pitch_bytes) {
    return buffer != 0 && pitch_bytes >= sizeof(uint32_t);
}
}

bool renderer_init(void) {
    g_ready = true;
    g_fill_operations = 0;
    g_blit_operations = 0;
    g_pixels_processed = 0;
    log_info("renderer: software raster backend ready.");
    return true;
}

bool renderer_ready(void) {
    return g_ready;
}

renderer_backend renderer_active_backend(void) {
    return renderer_backend::software;
}

uint64_t renderer_fill_rect(
    uint32_t *buffer,
    uint64_t width,
    uint64_t height,
    uint64_t pitch_bytes,
    int64_t x,
    int64_t y,
    int64_t rect_width,
    int64_t rect_height,
    uint32_t color) {
    if (!g_ready || !valid_buffer(buffer, pitch_bytes) ||
        rect_width <= 0 || rect_height <= 0) {
        return 0;
    }
    int64_t x0 = x;
    int64_t y0 = y;
    int64_t x1 = x + rect_width;
    int64_t y1 = y + rect_height;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > static_cast<int64_t>(width)) x1 = static_cast<int64_t>(width);
    if (y1 > static_cast<int64_t>(height)) y1 = static_cast<int64_t>(height);
    if (x1 <= x0 || y1 <= y0) return 0;

    uint64_t pixels = 0;
    for (int64_t row = y0; row < y1; row++) {
        uint32_t *line = reinterpret_cast<uint32_t *>(
            reinterpret_cast<uint8_t *>(buffer) + static_cast<uint64_t>(row) * pitch_bytes);
        for (int64_t column = x0; column < x1; column++) {
            line[column] = color;
            pixels++;
        }
    }
    g_fill_operations++;
    g_pixels_processed += pixels;
    return pixels;
}

uint64_t renderer_blit(
    uint32_t *destination,
    uint64_t destination_width,
    uint64_t destination_height,
    uint64_t destination_pitch_bytes,
    const uint32_t *source,
    uint64_t source_width,
    uint64_t source_height,
    uint64_t source_pitch_bytes,
    uint64_t copy_width,
    uint64_t copy_height) {
    if (!g_ready || destination == 0 || source == 0 ||
        destination_pitch_bytes < sizeof(uint32_t) ||
        source_pitch_bytes < sizeof(uint32_t)) {
        return 0;
    }
    if (copy_width > destination_width) copy_width = destination_width;
    if (copy_height > destination_height) copy_height = destination_height;
    if (copy_width > source_width) copy_width = source_width;
    if (copy_height > source_height) copy_height = source_height;

    uint64_t pixels = 0;
    for (uint64_t row = 0; row < copy_height; row++) {
        uint32_t *dst_line = reinterpret_cast<uint32_t *>(
            reinterpret_cast<uint8_t *>(destination) + row * destination_pitch_bytes);
        const uint32_t *src_line = reinterpret_cast<const uint32_t *>(
            reinterpret_cast<const uint8_t *>(source) + row * source_pitch_bytes);
        for (uint64_t column = 0; column < copy_width; column++) {
            dst_line[column] = src_line[column];
            pixels++;
        }
    }
    g_blit_operations++;
    g_pixels_processed += pixels;
    return pixels;
}

uint64_t renderer_fill_operations(void) {
    return g_fill_operations;
}

uint64_t renderer_blit_operations(void) {
    return g_blit_operations;
}

uint64_t renderer_pixels_processed(void) {
    return g_pixels_processed;
}
