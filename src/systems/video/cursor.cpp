#include "fortify/systems/video/cursor.h"
#include "fortify/systems/pci/pci.h"
#include "fortify/systems/logging/log.h"
#include "fortify/systems/memory/memory.h"
#include "fortify/systems/kernel/kernel_string.h"
#include "fortify/systems/subsystems/subsystems.h"

namespace {
constexpr uint64_t kPageSize = 4096;
constexpr uint16_t kVirtioGpuControlQueue = 0;
constexpr uint16_t kVirtioGpuCursorQueue = 1;
constexpr uint16_t kVirtioQueueSize = 16;
constexpr uint32_t kVirtioGpuResourceCreate2d = 0x0101;
constexpr uint32_t kVirtioGpuResourceAttachBacking = 0x0106;
constexpr uint32_t kVirtioGpuTransferToHost2d = 0x0105;
constexpr uint32_t kVirtioGpuResourceFlush = 0x0104;
constexpr uint32_t kVirtioGpuUpdateCursor = 0x0301;
constexpr uint32_t kVirtioGpuMoveCursor = 0x0300;
constexpr uint32_t kVirtioGpuFormatB8g8r8a8 = 1;
constexpr uint32_t kCursorSize = 64;

bool g_ready = false;
bool g_visible = false;
bool g_hardware_available = false;
bool g_hardware_ready = false;
bool g_modern = false;
int32_t g_x = 0;
int32_t g_y = 0;
uint64_t g_move_total = 0;
uint64_t g_update_total = 0;
const char *g_transport_stage = "not-started";
uint16_t g_io_base = 0;
uint64_t g_control_ring_phys = 0;
uint64_t g_cursor_ring_phys = 0;
uint8_t *g_control_ring = 0;
uint8_t *g_cursor_ring = 0;
uint8_t *g_control_request = 0;
uint8_t *g_control_response = 0;
uint64_t g_control_request_phys = 0;
uint64_t g_control_response_phys = 0;
uint8_t *g_cursor_request = 0;
uint8_t *g_cursor_response = 0;
uint64_t g_cursor_request_phys = 0;
uint64_t g_cursor_response_phys = 0;
uint64_t g_cursor_image_phys = 0;
uint8_t *g_cursor_image = 0;
uint16_t g_control_used_idx = 0;
uint16_t g_cursor_used_idx = 0;
uint64_t g_common_cfg_virt = 0;
uint64_t g_notify_cfg_virt = 0;
uint64_t g_notify_off_multiplier = 0;

struct virtq_desc {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} __attribute__((packed));

bool is_virtio_gpu(const pci_device &device) {
    return device.vendor_id == 0x1af4U &&
           (device.device_id == 0x1050U || device.device_id == 0x1010U) &&
           (device.class_code & 0xffffffU) == 0x038000U;
}

void set_transport_stage(const char *stage) {
    g_transport_stage = stage;
}

uint16_t get_io_base(const pci_device &device) {
    pci_bar bar = {};
    for (uint8_t i = 0; i < 6; i++) {
        if (pci_get_bar(&device, i, &bar) && bar.is_io) {
            return static_cast<uint16_t>(bar.address & 0xffffU);
        }
    }
    return 0;
}

void io_out8(uint16_t port, uint8_t value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}
void io_out16(uint16_t port, uint16_t value) {
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}
void io_out32(uint16_t port, uint32_t value) {
    __asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"(port));
}
uint16_t io_in16(uint16_t port) {
    uint16_t value = 0;
    __asm__ volatile ("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}
uint32_t io_in32(uint16_t port) {
    uint32_t value = 0;
    __asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

uint8_t pci_read8(const pci_device &device, uint8_t offset) {
    return static_cast<uint8_t>(pci_config_read32(device.bus, device.device,
                                                   device.function, offset) >> ((offset & 3U) * 8U));
}

void common_write32(uint64_t offset, uint32_t value) {
    *reinterpret_cast<volatile uint32_t *>(g_common_cfg_virt + offset) = value;
}
uint16_t common_read16(uint64_t offset) {
    return *reinterpret_cast<volatile uint16_t *>(g_common_cfg_virt + offset);
}
void common_write16(uint64_t offset, uint16_t value) {
    *reinterpret_cast<volatile uint16_t *>(g_common_cfg_virt + offset) = value;
}
void common_write64(uint64_t offset, uint64_t value) {
    volatile uint32_t *p = reinterpret_cast<volatile uint32_t *>(g_common_cfg_virt + offset);
    p[0] = static_cast<uint32_t>(value);
    p[1] = static_cast<uint32_t>(value >> 32U);
}
void common_write8(uint64_t offset, uint8_t value) {
    *reinterpret_cast<volatile uint8_t *>(g_common_cfg_virt + offset) = value;
}

uint64_t align_up(uint64_t value, uint64_t alignment);

bool map_modern_bar(const pci_device &device, uint8_t bar_index,
                    uint64_t cap_offset, uint64_t cap_length,
                    uint64_t *out_virt) {
    if (out_virt == 0) return false;
    pci_bar bar = {};
    if (!pci_get_bar(&device, bar_index, &bar) ||
        bar.is_io || bar.address == 0) return false;
    const uint64_t bar_phys = bar.address;
    const uint64_t hhdm = vmm_hhdm_offset();
    if (hhdm == 0) return false;
    const uint64_t page_count = align_up(cap_offset + cap_length, kPageSize) / kPageSize;
    for (uint64_t i = 0; i < page_count; i++) {
        const uint64_t phys = bar_phys + i * kPageSize;
        const uint64_t virt = hhdm + phys;
        if (!vmm_map_mmio_page(virt, phys)) return false;
    }
    *out_virt = hhdm + bar_phys + cap_offset;
    return true;
}

bool init_modern_transport(const pci_device &device) {
    uint32_t cap_ptr = pci_config_read32(device.bus, device.device,
                                         device.function, 0x34);
    uint8_t ptr = static_cast<uint8_t>(cap_ptr & 0xffU);
    uint64_t common_offset = 0;
    uint64_t common_length = 0;
    uint8_t common_bar = 0xffU;
    uint64_t notify_offset = 0;
    uint64_t notify_length = 0;
    uint8_t notify_bar = 0xffU;
    for (uint32_t i = 0; i < 32 && ptr != 0; i++) {
        const uint8_t next = pci_read8(device, static_cast<uint8_t>(ptr + 1U));
        const uint8_t cfg_type = pci_read8(device, static_cast<uint8_t>(ptr + 3U));
        const uint8_t bar = pci_read8(device, static_cast<uint8_t>(ptr + 4U));
        const uint32_t offset = pci_config_read32(device.bus, device.device,
                                                  device.function,
                                                  static_cast<uint8_t>(ptr + 8U));
        const uint32_t length = pci_config_read32(device.bus, device.device,
                                                  device.function,
                                                  static_cast<uint8_t>(ptr + 12U));
        if (cfg_type == 1) {
            common_bar = bar;
            common_offset = offset;
            common_length = length;
        } else if (cfg_type == 2) {
            notify_bar = bar;
            notify_offset = offset;
            notify_length = length;
            g_notify_off_multiplier =
                pci_config_read32(device.bus, device.device,
                                  device.function,
                                  static_cast<uint8_t>(ptr + 16U));
        }
        ptr = next;
    }
    if (common_bar == 0xffU || notify_bar == 0xffU) return false;
    uint64_t common_base = 0;
    uint64_t notify_base = 0;
    if (!map_modern_bar(device, common_bar, common_offset, common_length, &common_base) ||
        !map_modern_bar(device, notify_bar, notify_offset, notify_length, &notify_base)) {
        return false;
    }
    g_common_cfg_virt = common_base;
    g_notify_cfg_virt = notify_base;
    g_modern = true;

    uint32_t command = pci_config_read32(device.bus, device.device,
                                         device.function, 4);
    pci_config_write32(device.bus, device.device, device.function, 4,
                       command | 0x6);
    common_write8(0x14, 0);
    common_write8(0x14, 1);
    common_write32(0x08, 0);
    common_write32(0x0c, 0);
    common_write8(0x14, 11);
    common_write8(0x14, 15);
    return *reinterpret_cast<volatile uint8_t *>(g_common_cfg_virt + 0x14) == 15;
}

uint64_t align_up(uint64_t value, uint64_t alignment) {
    const uint64_t rem = value % alignment;
    return rem == 0 ? value : value + (alignment - rem);
}

uint64_t virtq_ring_bytes(void) {
    const uint64_t desc = sizeof(virtq_desc) * kVirtioQueueSize;
    const uint64_t avail = 6ULL + 2ULL * kVirtioQueueSize;
    return align_up(desc + avail, kPageSize) + 6ULL + 8ULL * kVirtioQueueSize;
}

void set_le32(uint8_t *buffer, uint64_t offset, uint32_t value) {
    buffer[offset] = static_cast<uint8_t>(value);
    buffer[offset + 1] = static_cast<uint8_t>(value >> 8);
    buffer[offset + 2] = static_cast<uint8_t>(value >> 16);
    buffer[offset + 3] = static_cast<uint8_t>(value >> 24);
}

uint16_t load_le16(const volatile uint8_t *buffer, uint64_t offset) {
    return static_cast<uint16_t>(buffer[offset]) |
           (static_cast<uint16_t>(buffer[offset + 1]) << 8);
}

void set_le16(uint8_t *buffer, uint64_t offset, uint16_t value) {
    buffer[offset] = static_cast<uint8_t>(value);
    buffer[offset + 1] = static_cast<uint8_t>(value >> 8);
}

uint32_t load_le32(const volatile uint8_t *buffer, uint64_t offset) {
    return static_cast<uint32_t>(buffer[offset]) |
           (static_cast<uint32_t>(buffer[offset + 1]) << 8) |
           (static_cast<uint32_t>(buffer[offset + 2]) << 16) |
           (static_cast<uint32_t>(buffer[offset + 3]) << 24);
}

bool alloc_frames(uint32_t count, uint64_t *phys) {
    if (phys == 0 || count == 0 || count > 8) return false;
    uint64_t frames[8] = {};
    for (uint32_t i = 0; i < count; i++) {
        if (!pmm_alloc_frame(&frames[i])) {
            for (uint32_t j = 0; j < i; j++) pmm_free_frame(frames[j]);
            return false;
        }
        if (i != 0 && frames[i] != frames[i - 1] + kPageSize) {
            for (uint32_t j = 0; j <= i; j++) pmm_free_frame(frames[j]);
            return false;
        }
    }
    *phys = frames[0];
    return true;
}

bool setup_queue(uint16_t queue, uint64_t ring_phys) {
    io_out16(static_cast<uint16_t>(g_io_base + 0x0e), queue);
    io_out32(static_cast<uint16_t>(g_io_base + 0x08), static_cast<uint32_t>(ring_phys / kPageSize));
    return io_in32(static_cast<uint16_t>(g_io_base + 0x08)) != 0;
}

bool setup_modern_queue(uint16_t queue, uint64_t ring_phys) {
    common_write16(0x16, queue);
    common_write16(0x18, kVirtioQueueSize);
    common_write64(0x20, ring_phys);
    common_write64(0x28, ring_phys + sizeof(virtq_desc) * kVirtioQueueSize);
    common_write64(0x30, ring_phys +
                  align_up(sizeof(virtq_desc) * kVirtioQueueSize +
                           (6ULL + 2ULL * kVirtioQueueSize),
                           kPageSize));
    common_write16(0x1a, 0);
    common_write16(0x18, kVirtioQueueSize);
    common_write16(0x1c, 1);
    return common_read16(0x18) == kVirtioQueueSize &&
           common_read16(0x1c) != 0;
}

bool send_control_request(const uint8_t *request, uint32_t request_len,
                          uint8_t *response, uint32_t response_len) {
    if (g_control_request == 0 || g_control_response == 0) return false;
    for (uint32_t i = 0; i < request_len && i < kPageSize; i++)
        g_control_request[i] = request[i];
    for (uint32_t i = 0; i < kPageSize; i++)
        g_control_response[i] = 0;

    virtq_desc *descs = reinterpret_cast<virtq_desc *>(g_control_ring);
    uint8_t *avail = g_control_ring + sizeof(virtq_desc) * kVirtioQueueSize;
    uint64_t used_offset = align_up(sizeof(virtq_desc) * kVirtioQueueSize +
                                    (6ULL + 2ULL * kVirtioQueueSize),
                                    kPageSize);
    volatile uint8_t *used = g_control_ring + used_offset;
    descs[0].addr = g_control_request_phys;
    descs[0].len = request_len;
    descs[0].flags = 1;
    descs[0].next = 1;
    descs[1].addr = g_control_response_phys;
    descs[1].len = kPageSize;
    descs[1].flags = 2;
    descs[1].next = 0;

    const uint16_t avail_idx = load_le16(avail, 2);
    set_le16(avail, 4 + 2 * (avail_idx % kVirtioQueueSize), 0);
    set_le16(avail, 2, static_cast<uint16_t>(avail_idx + 1));
    __asm__ volatile ("" : : : "memory");
    if (g_modern) {
        common_write16(0x16, kVirtioGpuControlQueue);
        const uint16_t notify_off = common_read16(0x1e);
        *reinterpret_cast<volatile uint16_t *>(
            g_notify_cfg_virt + g_notify_off_multiplier * notify_off) =
            kVirtioGpuControlQueue;
    } else {
        io_out16(static_cast<uint16_t>(g_io_base + 0x10), kVirtioGpuControlQueue);
    }

    const uint16_t expected = static_cast<uint16_t>(g_control_used_idx + 1);
    const uint64_t start = timer_ticks();
    uint32_t spins = 200000;
    while (load_le16(used, 2) != expected) {
        if (spins-- == 0 || timer_ticks() - start > 200) {
            return false;
        }
        __asm__ volatile ("pause");
    }
    g_control_used_idx = expected;
    uint32_t used_len = load_le32(used, 4 + ((expected - 1) % kVirtioQueueSize) * 8ULL + 4ULL);
    if (used_len < 24) return false;
    const uint32_t copy_len = used_len < response_len ? used_len : response_len;
    for (uint32_t i = 0; i < copy_len; i++) response[i] = g_control_response[i];
    return true;
}

bool send_cursor_request(const uint8_t *request, uint32_t request_len) {
    if (g_cursor_request == 0 || g_cursor_response == 0) return false;
    for (uint32_t i = 0; i < request_len && i < kPageSize; i++)
        g_cursor_request[i] = request[i];
    for (uint32_t i = 0; i < kPageSize; i++) g_cursor_response[i] = 0;
    virtq_desc *descs = reinterpret_cast<virtq_desc *>(g_cursor_ring);
    uint8_t *avail = g_cursor_ring + sizeof(virtq_desc) * kVirtioQueueSize;
    uint64_t used_offset = align_up(sizeof(virtq_desc) * kVirtioQueueSize +
                                    (6ULL + 2ULL * kVirtioQueueSize),
                                    kPageSize);
    volatile uint8_t *used = g_cursor_ring + used_offset;
    descs[0].addr = g_cursor_request_phys;
    descs[0].len = request_len;
    descs[0].flags = 1;
    descs[0].next = 1;
    descs[1].addr = g_cursor_response_phys;
    descs[1].len = kPageSize;
    descs[1].flags = 2;
    descs[1].next = 0;
    const uint16_t avail_idx = load_le16(avail, 2);
    set_le16(avail, 4 + 2 * (avail_idx % kVirtioQueueSize), 0);
    set_le16(avail, 2, static_cast<uint16_t>(avail_idx + 1));
    __asm__ volatile ("" : : : "memory");
    if (g_modern) {
        common_write16(0x16, kVirtioGpuCursorQueue);
        const uint16_t notify_off = common_read16(0x1e);
        *reinterpret_cast<volatile uint16_t *>(
            g_notify_cfg_virt + g_notify_off_multiplier * notify_off) =
            kVirtioGpuCursorQueue;
    } else {
        io_out16(static_cast<uint16_t>(g_io_base + 0x10), kVirtioGpuCursorQueue);
    }
    const uint16_t expected = static_cast<uint16_t>(g_cursor_used_idx + 1);
    const uint64_t start = timer_ticks();
    uint32_t spins = 200000;
    while (load_le16(used, 2) != expected) {
        if (spins-- == 0 || timer_ticks() - start > 200) {
            return false;
        }
        __asm__ volatile ("pause");
    }
    g_cursor_used_idx = expected;
    if (load_le32(used, 4 + ((expected - 1) % kVirtioQueueSize) * 8ULL + 4ULL) < 24)
        return false;
    g_update_total++;
    return true;
}

bool create_cursor_resource(void) {
    uint8_t create[40];
    uint8_t response[24];
    for (uint64_t i = 0; i < sizeof(create); i++) create[i] = 0;
    set_le32(create, 0, kVirtioGpuResourceCreate2d);
    set_le32(create, 24, 1);
    set_le32(create, 28, kVirtioGpuFormatB8g8r8a8);
    set_le32(create, 32, kCursorSize);
    set_le32(create, 36, kCursorSize);
    if (!send_control_request(create, 40, response, sizeof(response))) return false;
    return load_le32(response, 0) == 0x1100U;
}

bool attach_cursor_backing(void) {
    set_transport_stage("backing-attach");
    if (!alloc_frames(4, &g_cursor_image_phys)) return false;
    g_cursor_image = reinterpret_cast<uint8_t *>(vmm_hhdm_offset() + g_cursor_image_phys);
    for (uint64_t i = 0; i < kCursorSize * kCursorSize * 4ULL; i++) g_cursor_image[i] = 0;
    // 64x64 white arrow; X is a reserved transparent-pixel marker.
    static const char shape[17][13] = {
        "X           ", "XX          ", "XOX         ", "XOOX        ",
        "XOOOX       ", "XOOOOX      ", "XOOOOOX     ", "XOOOOOOX    ",
        "XOOOOOOOX   ", "XOOOOOOOOX  ", "XOOOOOXXXXX ", "XOOXOOX     ",
        "XOX XOOX    ", "XX  XOOX    ", "X    XOOX   ", "     XOOX   ",
        "      XX    "
    };
    for (uint32_t y = 0; y < 17; y++) {
        for (uint32_t x = 0; x < 12; x++) {
            if (shape[y][x] == ' ') continue;
            uint32_t *pixel = reinterpret_cast<uint32_t *>(g_cursor_image +
                              (y * kCursorSize + x) * 4);
            *pixel = shape[y][x] == 'X' ? 0xff0a0a0aU : 0xffffffffU;
        }
    }
    uint8_t attach[56];
    uint8_t response[24];
    for (uint64_t i = 0; i < sizeof(attach); i++) attach[i] = 0;
    set_le32(attach, 0, kVirtioGpuResourceAttachBacking);
    set_le32(attach, 24, 1);
    set_le32(attach, 28, 1);
    set_le32(attach, 32, static_cast<uint32_t>(g_cursor_image_phys));
    set_le32(attach, 36, static_cast<uint32_t>(g_cursor_image_phys >> 32));
    set_le32(attach, 40, kCursorSize * kCursorSize * 4U);
    set_le32(attach, 44, 0);
    if (!send_control_request(attach, 48, response, sizeof(response))) return false;
    return load_le32(response, 0) == 0x1100U;
}

bool transfer_and_flush_cursor(void) {
    set_transport_stage("transfer-flush");
    uint8_t transfer[56];
    uint8_t flush[52];
    uint8_t response[24];
    for (uint64_t i = 0; i < sizeof(transfer); i++) transfer[i] = 0;
    set_le32(transfer, 0, kVirtioGpuTransferToHost2d);
    set_le32(transfer, 24, 1);
    set_le32(transfer, 28, 0);
    set_le32(transfer, 32, 0);
    set_le32(transfer, 36, kCursorSize);
    set_le32(transfer, 40, kCursorSize);
    if (!send_control_request(transfer, 56, response, sizeof(response))) return false;
    if (load_le32(response, 0) != 0x1100U) return false;
    for (uint64_t i = 0; i < sizeof(flush); i++) flush[i] = 0;
    set_le32(flush, 0, kVirtioGpuResourceFlush);
    set_le32(flush, 24, 1);
    set_le32(flush, 28, 0);
    set_le32(flush, 32, 0);
    set_le32(flush, 36, kCursorSize);
    set_le32(flush, 40, kCursorSize);
    if (!send_control_request(flush, 52, response, sizeof(response))) return false;
    return load_le32(response, 0) == 0x1100U;
}

bool update_cursor_resource(bool visible) {
    set_transport_stage(visible ? "cursor-update" : "cursor-hide");
    uint8_t update[56];
    for (uint64_t i = 0; i < sizeof(update); i++) update[i] = 0;
    set_le32(update, 0, kVirtioGpuUpdateCursor);
    set_le32(update, 24, 0);
    set_le32(update, 28, static_cast<uint32_t>(g_x));
    set_le32(update, 32, static_cast<uint32_t>(g_y));
    set_le32(update, 40, visible ? 1 : 0);
    set_le32(update, 44, 0);
    set_le32(update, 48, 0);
    return send_cursor_request(update, 56);
}

bool move_cursor_resource(void) {
    uint8_t move[40];
    for (uint64_t i = 0; i < sizeof(move); i++) move[i] = 0;
    set_le32(move, 0, kVirtioGpuMoveCursor);
    set_le32(move, 24, 0);
    set_le32(move, 28, static_cast<uint32_t>(g_x));
    set_le32(move, 32, static_cast<uint32_t>(g_y));
    return send_cursor_request(move, 40);
}
}

bool cursor_init(void) {
    g_ready = true;
    g_visible = false;
    g_hardware_available = false;
    g_hardware_ready = false;
    g_x = g_y = 0;
    g_move_total = 0;
    g_update_total = 0;
    for (uint64_t i = 0; i < pci_device_count(); i++) {
        pci_device device = {};
        if (pci_get_device(i, &device) && is_virtio_gpu(device)) {
            g_hardware_available = true;
            g_io_base = get_io_base(device);
            set_transport_stage(g_io_base != 0 ? "bar-ready" : "bar-missing");
            if (pmm_ready() && vmm_ready()) {
                if (g_io_base == 0) {
                    if (!init_modern_transport(device)) {
                        set_transport_stage("modern-caps-missing");
                        break;
                    }
                    set_transport_stage("modern-ready");
                    const uint64_t ring_bytes = virtq_ring_bytes();
                    const uint32_t ring_pages = static_cast<uint32_t>(align_up(ring_bytes, kPageSize) / kPageSize);
                    if (!alloc_frames(ring_pages, &g_control_ring_phys) ||
                        !alloc_frames(ring_pages, &g_cursor_ring_phys)) {
                        set_transport_stage("modern-ring-dma-failed");
                        break;
                    }
                    const uint64_t hhdm = vmm_hhdm_offset();
                    g_control_ring = reinterpret_cast<uint8_t *>(hhdm + g_control_ring_phys);
                    g_cursor_ring = reinterpret_cast<uint8_t *>(hhdm + g_cursor_ring_phys);
                    for (uint64_t j = 0; j < ring_bytes; j++) g_control_ring[j] = 0;
                    for (uint64_t j = 0; j < ring_bytes; j++) g_cursor_ring[j] = 0;
                    if (!pmm_alloc_frame(&g_control_request_phys) ||
                        !pmm_alloc_frame(&g_control_response_phys) ||
                        !pmm_alloc_frame(&g_cursor_request_phys) ||
                        !pmm_alloc_frame(&g_cursor_response_phys)) {
                        set_transport_stage("modern-request-dma-failed");
                        break;
                    }
                    g_control_request = reinterpret_cast<uint8_t *>(hhdm + g_control_request_phys);
                    g_control_response = reinterpret_cast<uint8_t *>(hhdm + g_control_response_phys);
                    g_cursor_request = reinterpret_cast<uint8_t *>(hhdm + g_cursor_request_phys);
                    g_cursor_response = reinterpret_cast<uint8_t *>(hhdm + g_cursor_response_phys);
                    for (uint64_t j = 0; j < kPageSize; j++) {
                        g_control_request[j] = 0;
                        g_control_response[j] = 0;
                        g_cursor_request[j] = 0;
                        g_cursor_response[j] = 0;
                    }
                    if (!setup_modern_queue(kVirtioGpuControlQueue, g_control_ring_phys) ||
                        !setup_modern_queue(kVirtioGpuCursorQueue, g_cursor_ring_phys)) {
                        set_transport_stage("modern-queue-failed");
                        break;
                    }
                    set_transport_stage("resource-create");
                    if (create_cursor_resource() &&
                        attach_cursor_backing() &&
                        transfer_and_flush_cursor() &&
                        update_cursor_resource(true)) {
                        g_hardware_ready = true;
                        set_transport_stage("ready");
                    }
                } else {
                set_transport_stage("legacy-reset");
                uint32_t command = pci_config_read32(device.bus, device.device,
                                                     device.function, 4);
                pci_config_write32(device.bus, device.device, device.function, 4,
                                   command | 0x5);
                io_out8(static_cast<uint16_t>(g_io_base + 0x12), 0);
                io_out8(static_cast<uint16_t>(g_io_base + 0x12), 1);
                io_out32(static_cast<uint16_t>(g_io_base + 4), 0);
                io_out8(static_cast<uint16_t>(g_io_base + 0x12), 3);

                io_out16(static_cast<uint16_t>(g_io_base + 0x0e), kVirtioGpuControlQueue);
                if (io_in16(static_cast<uint16_t>(g_io_base + 0x0c)) < kVirtioQueueSize) {
                    set_transport_stage("control-queue-missing");
                    break;
                }
                io_out16(static_cast<uint16_t>(g_io_base + 0x0e), kVirtioGpuCursorQueue);
                if (io_in16(static_cast<uint16_t>(g_io_base + 0x0c)) < kVirtioQueueSize) {
                    set_transport_stage("cursor-queue-missing");
                    break;
                }

                const uint64_t ring_bytes = virtq_ring_bytes();
                const uint32_t ring_pages = static_cast<uint32_t>(align_up(ring_bytes, kPageSize) / kPageSize);
                if (!alloc_frames(ring_pages, &g_control_ring_phys)) {
                    set_transport_stage("control-ring-dma-failed");
                    break;
                }
                if (!alloc_frames(ring_pages, &g_cursor_ring_phys)) {
                    set_transport_stage("cursor-ring-dma-failed");
                    break;
                }
                const uint64_t hhdm = vmm_hhdm_offset();
                g_control_ring = reinterpret_cast<uint8_t *>(hhdm + g_control_ring_phys);
                g_cursor_ring = reinterpret_cast<uint8_t *>(hhdm + g_cursor_ring_phys);
                for (uint64_t j = 0; j < ring_bytes; j++) g_control_ring[j] = 0;
                for (uint64_t j = 0; j < ring_bytes; j++) g_cursor_ring[j] = 0;

                if (!pmm_alloc_frame(&g_control_request_phys) ||
                    !pmm_alloc_frame(&g_control_response_phys) ||
                    !pmm_alloc_frame(&g_cursor_request_phys) ||
                    !pmm_alloc_frame(&g_cursor_response_phys)) {
                    set_transport_stage("request-dma-failed");
                    break;
                }
                g_control_request = reinterpret_cast<uint8_t *>(hhdm + g_control_request_phys);
                g_control_response = reinterpret_cast<uint8_t *>(hhdm + g_control_response_phys);
                g_cursor_request = reinterpret_cast<uint8_t *>(hhdm + g_cursor_request_phys);
                g_cursor_response = reinterpret_cast<uint8_t *>(hhdm + g_cursor_response_phys);
                for (uint64_t j = 0; j < kPageSize; j++) {
                    g_control_request[j] = 0;
                    g_control_response[j] = 0;
                    g_cursor_request[j] = 0;
                    g_cursor_response[j] = 0;
                }

                if (!setup_queue(kVirtioGpuControlQueue, g_control_ring_phys) ||
                    !setup_queue(kVirtioGpuCursorQueue, g_cursor_ring_phys)) {
                    set_transport_stage("queue-pf-failed");
                    break;
                }
                io_out8(static_cast<uint16_t>(g_io_base + 0x12), 15);
                set_transport_stage("resource-create");
                if (create_cursor_resource() &&
                    attach_cursor_backing() &&
                    transfer_and_flush_cursor() &&
                    update_cursor_resource(true)) {
                    g_hardware_ready = true;
                    set_transport_stage("ready");
                }
            }
            }
            break;
        }
    }
    log_info(g_hardware_ready ?
             "cursor: VirtIO-GPU cursor transport ready." :
             g_hardware_available ?
             "cursor: VirtIO-GPU cursor device detected; software fallback active." :
             "cursor: software fallback active.");
    return true;
}

cursor_backend cursor_active_backend(void) {
    return g_hardware_ready ? cursor_backend::virtio_gpu :
                              cursor_backend::software;
}

bool cursor_hardware_available(void) {
    return g_hardware_available;
}

void cursor_set_position(int32_t x, int32_t y) {
    if (!g_ready) return;
    g_x = x;
    g_y = y;
    g_move_total++;
    if (g_hardware_ready) (void)move_cursor_resource();
}

bool cursor_set_visible(bool visible) {
    if (!g_ready) return false;
    g_visible = visible;
    if (g_hardware_ready) {
        (void)update_cursor_resource(visible);
    }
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

bool cursor_hardware_ready(void) {
    return g_hardware_ready;
}

uint64_t cursor_update_total(void) {
    return g_update_total;
}

const char *cursor_transport_stage(void) {
    return g_transport_stage;
}
