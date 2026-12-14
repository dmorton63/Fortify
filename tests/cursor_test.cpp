#include "fortify/systems/video/cursor.h"
#include "fortify/systems/pci/pci.h"

#include <cassert>
#include <cstdio>

extern "C" uint32_t fortify_pci_test_read32(uint8_t bus, uint8_t device,
                                             uint8_t function, uint8_t offset) {
    if (bus == 0 && device == 2 && function == 0) {
        if (offset == 0) return 0x040515adU;
        if (offset == 8) return 0x03800000U;
        if (offset == 4) return 0x00000006U;
        if (offset == 12) return 0x00000000U;
        if (offset == 16) return 0x00004561U;
        if (offset == 20) return 0xfe000000U;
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
    assert(pci_device_count() == 1);
    pci_device device = {};
    assert(pci_get_device(0, &device));
    assert(device.vendor_id == 0x15adU);
    assert(device.device_id == 0x0405U);
    assert(device.class_code == 0x038000U);
    pci_bar bar = {};
    assert(pci_get_bar(&device, 0, &bar));
    assert(bar.address == 0x4560ULL);
    assert(bar.is_io);
    assert(cursor_init());
    assert(cursor_active_backend() == cursor_backend::software);
    assert(cursor_hardware_available());
    cursor_set_position(100, 200);
    assert(cursor_x() == 100);
    assert(cursor_y() == 200);
    assert(cursor_move_total() == 1);
    assert(cursor_set_visible(true));
    assert(cursor_visible());
    std::puts("PASS: cursor software fallback and VMware SVGA detection");
}
