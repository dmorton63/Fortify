#include "fortify/systems/video/cursor.h"
#include "fortify/systems/pci/pci.h"

#include <cassert>
#include <cstdio>

extern "C" uint32_t fortify_pci_test_read32(uint8_t bus, uint8_t device,
                                             uint8_t function, uint8_t offset) {
    if (bus == 0 && device == 2 && function == 0) {
        if (offset == 0) return 0x10501af4U;
        if (offset == 8) return 0x03800000U;
        if (offset == 4) return 0x00000006U;
        if (offset == 12) return 0x00000000U;
    }
    return 0xffffffffU;
}
extern "C" void fortify_pci_test_write32(uint8_t, uint8_t, uint8_t, uint8_t, uint32_t) {}
void log_info(const char *) {}
void serial_write(const char *) {}
bool pmm_ready(void) { return false; }
bool vmm_ready(void) { return false; }
bool vmm_map_mmio_page(uint64_t, uint64_t) { return false; }
bool pmm_alloc_frame(uint64_t *) { return false; }
bool pmm_free_frame(uint64_t) { return false; }
uint64_t vmm_hhdm_offset(void) { return 0; }
uint64_t timer_ticks(void) { return 0; }

int main() {
    assert(pci_init());
    assert(cursor_init());
    assert(cursor_active_backend() == cursor_backend::software);
    assert(cursor_hardware_available());
    cursor_set_position(100, 200);
    assert(cursor_x() == 100);
    assert(cursor_y() == 200);
    assert(cursor_move_total() == 1);
    assert(cursor_set_visible(true));
    assert(cursor_visible());
    std::puts("PASS: cursor software fallback and VirtIO-GPU detection");
}
