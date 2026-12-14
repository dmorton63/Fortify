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
constexpr uint32_t kSvgaRegEnable = 1;
constexpr uint32_t kSvgaRegFifoStart = 18;
constexpr uint32_t kSvgaRegFifoSize = 19;
constexpr uint32_t kSvgaRegConfigDone = 20;
constexpr uint32_t kSvgaRegSync = 21;
constexpr uint32_t kSvgaRegBusy = 22;
constexpr uint32_t kSvgaRegCursorId = 24;
constexpr uint32_t kSvgaRegCursorX = 25;
constexpr uint32_t kSvgaRegCursorY = 26;
constexpr uint32_t kSvgaRegCursorOn = 27;
constexpr uint32_t kSvgaFifoMin = 0;
constexpr uint32_t kSvgaFifoMax = 1;
constexpr uint32_t kSvgaFifoNext = 2;
constexpr uint32_t kSvgaFifoStop = 3;
constexpr uint32_t kSvgaCmdDefineCursor = 19;
constexpr uint32_t kCursorSize = 32;
constexpr uint64_t kPageSize = 4096;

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
volatile uint32_t *g_fifo = 0;
uint32_t g_fifo_size = 0;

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

bool fifo_has_space(uint32_t min, uint32_t next, uint32_t stop,
                    uint32_t max, uint32_t needed) {
    if (next >= max || stop >= max || min >= max) return false;
    if (next >= stop) {
        if (max - next >= needed) return true;
        return stop > min && stop - min >= needed;
    }
    return stop - next >= needed;
}

bool initialize_fifo(void) {
    g_stage = "fifo-info";
    if (!pmm_ready() || !vmm_ready()) {
        g_stage = "fifo-memory-not-ready";
        return false;
    }
    const uint32_t fifo_start = read_reg(kSvgaRegFifoStart);
    g_fifo_size = read_reg(kSvgaRegFifoSize);
    if (fifo_start == 0 || g_fifo_size < 0x1040U) {
        g_stage = "fifo-info-invalid";
        return false;
    }

    pci_device device = {};
    bool found = false;
    for (uint64_t i = 0; i < pci_device_count(); i++) {
        if (pci_get_device(i, &device) && is_vmware_svga(device)) {
            found = true;
            break;
        }
    }
    if (!found) return false;

    pci_bar bar = {};
    if (!pci_get_bar(&device, 1, &bar) || bar.address == 0) {
        g_stage = "fifo-bar1-missing";
        return false;
    }
    const uint64_t fifo_phys = bar.address + fifo_start;
    const uint64_t fifo_bytes = g_fifo_size;
    const uint32_t pages = static_cast<uint32_t>(
        (fifo_bytes + kPageSize - 1U) / kPageSize);
    for (uint32_t i = 0; i < pages; i++) {
        if (!vmm_map_mmio_page(vmm_hhdm_offset() + fifo_phys + i * kPageSize,
                               fifo_phys + i * kPageSize)) {
            return false;
        }
    }
    g_fifo = reinterpret_cast<volatile uint32_t *>(vmm_hhdm_offset() + fifo_phys);

    write_reg(kSvgaRegConfigDone, 0);
    uint32_t min = g_fifo[kSvgaFifoMin];
    uint32_t max = g_fifo[kSvgaFifoMax];
    if (min == 0 && max == 0) {
        min = 0x1000U;
        if (min < 16U) min = 16U;
        max = g_fifo_size;
        g_fifo[kSvgaFifoMin] = min;
        g_fifo[kSvgaFifoMax] = max;
        g_fifo[kSvgaFifoNext] = min;
        g_fifo[kSvgaFifoStop] = min;
        __asm__ volatile ("" : : : "memory");
    } else if (min < 16U || max > g_fifo_size || min >= max) {
        return false;
    } else {
        g_fifo[kSvgaFifoNext] = min;
        g_fifo[kSvgaFifoStop] = min;
        __asm__ volatile ("" : : : "memory");
    }
    write_reg(kSvgaRegConfigDone, 1);
    return true;
}

void define_cursor(void) {
    if (g_fifo == 0) return;
    const uint32_t width = kCursorSize;
    const uint32_t height = kCursorSize;
    const uint32_t dwords_per_mask_row =
        (width + 31U) >> 5U;
    const uint32_t mask_dwords = dwords_per_mask_row * height;
    const uint32_t image_dwords = width * height;
    const uint32_t header_dwords = 8;
    const uint32_t total_dwords = header_dwords + mask_dwords + image_dwords;
    const uint32_t total_bytes = total_dwords * sizeof(uint32_t);

    uint32_t min = g_fifo[kSvgaFifoMin];
    uint32_t max = g_fifo[kSvgaFifoMax];
    uint32_t next = g_fifo[kSvgaFifoNext];
    uint32_t stop = g_fifo[kSvgaFifoStop];
    if (!fifo_has_space(min, next, stop, max, total_bytes)) return;
    if (next + total_bytes > max) next = min;

    volatile uint32_t *cmd =
        reinterpret_cast<volatile uint32_t *>(
            reinterpret_cast<volatile uint8_t *>(g_fifo) + next);
    cmd[0] = kSvgaCmdDefineCursor;
    cmd[1] = 0;
    cmd[2] = 0;
    cmd[3] = 0;
    cmd[4] = width;
    cmd[5] = height;
    cmd[6] = 0;
    cmd[7] = 32;

    const uint32_t mask_bytes_total = mask_dwords * sizeof(uint32_t);
    volatile uint8_t *mask_bytes =
        reinterpret_cast<volatile uint8_t *>(&cmd[header_dwords]);
    for (uint32_t i = 0; i < mask_bytes_total; i++) mask_bytes[i] = 0;

    const uint32_t mask_bpl = (width + 7U) >> 3U;
    for (uint32_t y = 0; y < height; y++) {
        uint8_t row_mask[4] = {};
        for (uint32_t x = 0; x < width; x++) {
            if (x < 12U && y < 17U) {
                const char shape[17][13] = {
                    "X           ", "XX          ", "XOX         ", "XOOX        ",
                    "XOOOX       ", "XOOOOX      ", "XOOOOOX     ", "XOOOOOOX    ",
                    "XOOOOOOOX   ", "XOOOOOOOOX  ", "XOOOOOXXXXX ", "XOOXOOX     ",
                    "XOX XOOX    ", "XX  XOOX    ", "X    XOOX   ", "     XOOX   ",
                    "      XX    "
                };
                const char c = shape[y][x];
                if (c == ' ') continue;
                const uint32_t byte_index = x >> 3U;
                const uint8_t bit = static_cast<uint8_t>(0x80U >> (x & 7U));
                if (c == 'X') row_mask[byte_index] |= bit;
            }
        }
        const uint32_t dst = y * mask_bpl;
        for (uint32_t b = 0; b < mask_bpl; b++) mask_bytes[dst + b] = row_mask[b];
    }

    const uint32_t image_base = header_dwords + mask_dwords;
    for (uint32_t y = 0; y < height; y++) {
        for (uint32_t x = 0; x < width; x++) {
            uint32_t pixel = 0;
            if (x < 12U && y < 17U) {
                const char shape[17][13] = {
                    "X           ", "XX          ", "XOOX        ", "XOOOX       ",
                    "XOOOOX      ", "XOOOOOX     ", "XOOOOOOX    ", "XOOOOOOOX   ",
                    "XOOOOOOOOX  ", "XOOOOOXXXXX ", "XOOXOOX     ", "XOX XOOX    ",
                    "XX  XOOX    ", "X    XOOX   ", "     XOOX   ", "      XX    ",
                    ""
                };
                const char c = shape[y][x];
                if (c != ' ' && c != '\0') {
                    pixel = (c == 'X') ? 0x00000000U : 0x00ffffffU;
                }
            }
            cmd[image_base + y * width + x] = pixel;
        }
    }

    __asm__ volatile ("" : : : "memory");
    next += total_bytes;
    if (next >= max) next = min;
    g_fifo[kSvgaFifoNext] = next;
    __asm__ volatile ("" : : : "memory");

    write_reg(kSvgaRegCursorId, 0);
    write_reg(kSvgaRegSync, 1);
    for (uint32_t i = 0; i < 10000U; i++) {
        if (read_reg(kSvgaRegBusy) == 0) break;
    }
    write_reg(kSvgaRegCursorOn, g_visible ? 1U : 0U);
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

        write_reg(kSvgaRegEnable, 1);
        write_reg(kSvgaRegCursorId, 0);
        write_reg(kSvgaRegCursorOn, 0);
        const uint32_t off_read = read_reg(kSvgaRegCursorOn);
        write_reg(kSvgaRegCursorOn, 1);
        const uint32_t on_read = read_reg(kSvgaRegCursorOn);
        if ((off_read & 1U) == 0 && (on_read & 1U) == 1) {
            g_visible = true;
            g_hardware_ready = true;
            write_reg(kSvgaRegCursorX, 0);
            write_reg(kSvgaRegCursorY, 0);
            if (initialize_fifo()) {
                define_cursor();
                g_stage = "vmware-svga-ready";
                g_hardware_ready = true;
            } else {
                g_hardware_ready = false;
            }
        } else {
            write_reg(kSvgaRegCursorOn, 0);
            g_visible = false;
            g_hardware_ready = false;
            g_stage = "cursor-on-latch-failed";
        }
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
    if (g_hardware_ready) write_reg(kSvgaRegCursorX, static_cast<uint32_t>(x));
    if (g_hardware_ready) write_reg(kSvgaRegCursorY, static_cast<uint32_t>(y));
}

bool cursor_set_visible(bool visible) {
    if (!g_ready) return false;
    g_visible = visible;
    if (g_hardware_ready) write_reg(kSvgaRegCursorOn, visible ? 1U : 0U);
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
