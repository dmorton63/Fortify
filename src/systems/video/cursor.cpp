#include "fortify/systems/video/cursor.h"
#include "fortify/systems/pci/pci.h"
#include "fortify/systems/logging/log.h"
#include "fortify/systems/memory/memory.h"

namespace {
constexpr uint16_t kVmwareVendor = 0x15AD;
constexpr uint16_t kVmwareSvgaDevice = 0x0405;
constexpr uint32_t kSvgaId0 = 0x90000000U;
constexpr uint32_t kSvgaId1 = 0x90000001U;
constexpr uint32_t kSvgaId2 = 0x90000002U;
constexpr uint32_t kSvgaRegId = 0;

bool g_ready = false;
bool g_visible = false;
bool g_hardware_available = false;
bool g_hardware_ready = false;
int32_t g_x = 0;
int32_t g_y = 0;
uint64_t g_move_total = 0;
uint64_t g_update_total = 0;
const char *g_stage = "software-fallback";
uint16_t g_io_base = 0;

bool is_vmware_svga(const pci_device &device) {
    return device.vendor_id == kVmwareVendor &&
           device.device_id == kVmwareSvgaDevice;
}

void io_out32(uint16_t port, uint32_t value) {
    __asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"(port));
}

uint32_t io_in32(uint16_t port) {
    uint32_t value = 0;
    __asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

uint32_t read_reg(uint32_t reg) {
    if (g_io_base == 0) return 0;
    io_out32(g_io_base, reg);
    return io_in32(static_cast<uint16_t>(g_io_base + 1U));
}

void write_reg(uint32_t reg, uint32_t value) {
    if (g_io_base == 0) return;
    io_out32(g_io_base, reg);
    io_out32(static_cast<uint16_t>(g_io_base + 1U), value);
}

}

bool cursor_init(void) {
    g_ready = true;
    g_visible = false;
    g_hardware_available = false;
    g_hardware_ready = false;
    g_x = g_y = 0;
    g_move_total = g_update_total = 0;

    for (uint64_t i = 0; i < pci_device_count(); i++) {
        pci_device device = {};
        if (!pci_get_device(i, &device) || !is_vmware_svga(device)) continue;
        g_hardware_available = true;
        g_stage = "vmware-detected";
        pci_bar bar = {};
        if (!pci_get_bar(&device, 0, &bar) || !bar.is_io) {
            g_stage = "bar0-missing";
            continue;
        }
        g_io_base = static_cast<uint16_t>(bar.address);
        if (!pmm_ready() || !vmm_ready()) {
            g_stage = "memory-not-ready";
            break;
        }

        uint32_t command = pci_config_read32(device.bus, device.device,
                                             device.function, 4);
        pci_config_write32(device.bus, device.device, device.function, 4,
                           command | 0x07U);

        const uint32_t original_id = read_reg(kSvgaRegId);
        write_reg(kSvgaRegId, kSvgaId2);
        uint32_t id = read_reg(kSvgaRegId);
        if (id != kSvgaId2) {
            write_reg(kSvgaRegId, kSvgaId1);
            id = read_reg(kSvgaRegId);
        }
        if (id != kSvgaId2 && id != kSvgaId1 && id != kSvgaId0) {
            g_io_base = 0;
            g_stage = "svga-id-failed";
            break;
        }
        (void)original_id;
        g_stage = "svga-id-ready-software-fallback";
        g_hardware_ready = false;
        g_visible = false;
        break;
    }
    log_info(g_hardware_ready ?
             "cursor: VMware SVGA hardware cursor ready." :
             g_hardware_available ?
             "cursor: VMware SVGA detected; software fallback active." :
             "cursor: software fallback active.");
    return true;
}

cursor_backend cursor_active_backend(void) {
    return g_hardware_ready ? cursor_backend::vmware_svga :
                              cursor_backend::software;
}

bool cursor_hardware_available(void) {
    return g_hardware_available;
}

bool cursor_hardware_ready(void) {
    return g_hardware_ready;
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
    return g_update_total;
}

const char *cursor_transport_stage(void) {
    return g_stage;
}
