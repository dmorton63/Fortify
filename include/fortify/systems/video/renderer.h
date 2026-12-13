#ifndef FORTIFY_RENDERER_H
#define FORTIFY_RENDERER_H

#include <stdbool.h>
#include <stdint.h>

enum class renderer_backend : uint8_t {
    software = 0,
};

bool renderer_init(void);
bool renderer_ready(void);
renderer_backend renderer_active_backend(void);
uint64_t renderer_fill_rect(
    uint32_t *buffer,
    uint64_t width,
    uint64_t height,
    uint64_t pitch_bytes,
    int64_t x,
    int64_t y,
    int64_t rect_width,
    int64_t rect_height,
    uint32_t color);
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
    uint64_t copy_height);
uint64_t renderer_fill_operations(void);
uint64_t renderer_blit_operations(void);
uint64_t renderer_pixels_processed(void);

#endif
