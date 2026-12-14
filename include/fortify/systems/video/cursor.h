#ifndef FORTIFY_CURSOR_H
#define FORTIFY_CURSOR_H

#include <stdbool.h>
#include <stdint.h>

enum class cursor_backend : uint8_t {
    software = 0,
    vmware_svga = 1,
};

bool cursor_init(void);
cursor_backend cursor_active_backend(void);
bool cursor_hardware_available(void);
bool cursor_hardware_ready(void);
uint64_t cursor_update_total(void);
const char *cursor_transport_stage(void);
uint32_t cursor_fifo_start(void);
uint32_t cursor_fifo_size(void);
uint32_t cursor_fifo_min(void);
uint32_t cursor_fifo_max(void);
uint32_t cursor_fifo_next(void);
uint32_t cursor_fifo_stop(void);
bool cursor_hardware_on_readback(void);
void cursor_set_position(int32_t x, int32_t y);
bool cursor_set_visible(bool visible);
bool cursor_visible(void);
int32_t cursor_x(void);
int32_t cursor_y(void);
uint64_t cursor_move_total(void);

#endif
