#include "fortify/systems/video/cursor.h"
#include "fortify/systems/pci/pci.h"
#include "fortify/systems/logging/log.h"

namespace {
bool g_ready = false;
bool g_visible = false;
bool g_hardware_available = false;
int32_t g_x = 0;
int32_t g_y = 0;
uint64_t g_move_total = 0;

bool is_virtio_gpu(const pci_device &device) {
    return device.vendor_id == 0x1af4U &&
           (device.device_id == 0x1050U || device.device_id == 0x1010U) &&
           (device.class_code & 0xffffffU) == 0x038000U;
}
}

bool cursor_init(void) {
    g_ready = true;
    g_visible = false;
    g_hardware_available = false;
    g_x = g_y = 0;
    g_move_total = 0;
    for (uint64_t i = 0; i < pci_device_count(); i++) {
        pci_device device = {};
        if (pci_get_device(i, &device) && is_virtio_gpu(device)) {
            g_hardware_available = true;
            break;
        }
    }
    log_info(g_hardware_available ?
             "cursor: VirtIO-GPU device detected; software fallback active." :
             "cursor: software fallback active.");
    return true;
}

cursor_backend cursor_active_backend(void) {
    return cursor_backend::software;
}

bool cursor_hardware_available(void) {
    return g_hardware_available;
}

bool cursor_hardware_ready(void) {
    return false;
}

void cursor_set_position(int32_t x, int32_t y) {
    if (!g_ready) return;
    g_x = x;
    g_y = y;
    g_move_total++;
}

bool cursor_set_visible(bool visible) {
    if (!g_ready) return false;
    g_visible = visible;
    return true;
}

bool cursor_visible(void) {
    return g_visible;
}

int32_t cursor_x(void) {
    return g_x;
}

int32_t cursor_y(void) {
    return g_y;
}

uint64_t cursor_move_total(void) {
    return g_move_total;
}

uint64_t cursor_update_total(void) {
    return 0;
}

const char *cursor_transport_stage(void) {
    return "detection-only";
}
