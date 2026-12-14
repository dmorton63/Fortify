#include "fortify/systems/pci/pci.h"
#include "fortify/systems/logging/log.h"

#ifndef FORTIFY_PCI_HOST_TEST
#define FORTIFY_PCI_HOST_TEST 0
#endif

namespace {
pci_device g_devices[kPciMaxDevices] = {};
pci_driver g_drivers[kPciMaxDrivers] = {};
uint64_t g_device_count = 0;
uint64_t g_driver_count = 0;
bool g_ready = false;
uint64_t g_probe_count = 0;

#ifdef FORTIFY_PCI_HOST_TEST
extern "C" uint32_t fortify_pci_test_read32(uint8_t, uint8_t, uint8_t, uint8_t);
extern "C" void fortify_pci_test_write32(uint8_t, uint8_t, uint8_t, uint8_t, uint32_t);
#else
uint32_t fortify_pci_test_read32(uint8_t, uint8_t, uint8_t, uint8_t) { return 0xffffffffU; }
void fortify_pci_test_write32(uint8_t, uint8_t, uint8_t, uint8_t, uint32_t) {}
#endif

uint32_t read32(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset) {
#if FORTIFY_PCI_HOST_TEST
    return fortify_pci_test_read32(bus, device, function, offset);
#else
    const uint32_t address = 0x80000000U |
        (static_cast<uint32_t>(bus) << 16U) |
        (static_cast<uint32_t>(device) << 11U) |
        (static_cast<uint32_t>(function) << 8U) |
        (static_cast<uint32_t>(offset) & 0xfcU);
    __asm__ volatile ("outl %0, %1" : : "a"(address), "Nd"(static_cast<uint16_t>(0xcf8)));
    uint32_t value = 0;
    __asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"(static_cast<uint16_t>(0xcfc)));
    return value;
#endif
}

void write32(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset, uint32_t value) {
#if FORTIFY_PCI_HOST_TEST
    fortify_pci_test_write32(bus, device, function, offset, value);
#else
    const uint32_t address = 0x80000000U |
        (static_cast<uint32_t>(bus) << 16U) |
        (static_cast<uint32_t>(device) << 11U) |
        (static_cast<uint32_t>(function) << 8U) |
        (static_cast<uint32_t>(offset) & 0xfcU);
    __asm__ volatile ("outl %0, %1" : : "a"(address), "Nd"(static_cast<uint16_t>(0xcf8)));
    __asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"(static_cast<uint16_t>(0xcfc)));
#endif
}

bool driver_matches(const pci_driver &driver, const pci_device &device) {
    if (driver.vendor_id != 0xffffU && driver.vendor_id != device.vendor_id) return false;
    if (driver.device_id != 0xffffU && driver.device_id != device.device_id) return false;
    if (driver.class_mask != 0U &&
        (device.class_code & driver.class_mask) != (driver.class_code & driver.class_mask)) {
        return false;
    }
    return true;
}
}

bool pci_init(void) {
    g_device_count = 0;
    g_driver_count = 0;
    g_probe_count = 0;
    g_ready = true;
    for (uint64_t bus = 0; bus < 256 && g_device_count < kPciMaxDevices; bus++) {
        for (uint64_t device = 0; device < 32 && g_device_count < kPciMaxDevices; device++) {
            for (uint64_t function = 0; function < 8 && g_device_count < kPciMaxDevices; function++) {
                const uint32_t id = read32(static_cast<uint8_t>(bus),
                                           static_cast<uint8_t>(device),
                                           static_cast<uint8_t>(function), 0);
                const uint16_t vendor_id = static_cast<uint16_t>(id & 0xffffU);
                if (vendor_id == 0xffffU) continue;
                const uint32_t class_rev = read32(static_cast<uint8_t>(bus),
                                                  static_cast<uint8_t>(device),
                                                  static_cast<uint8_t>(function), 8);
                const uint32_t command_status = read32(static_cast<uint8_t>(bus),
                                                       static_cast<uint8_t>(device),
                                                       static_cast<uint8_t>(function), 4);
                const uint32_t header = read32(static_cast<uint8_t>(bus),
                                               static_cast<uint8_t>(device),
                                               static_cast<uint8_t>(function), 0xc);
                pci_device &entry = g_devices[g_device_count++];
                entry.bus = static_cast<uint8_t>(bus);
                entry.device = static_cast<uint8_t>(device);
                entry.function = static_cast<uint8_t>(function);
                entry.vendor_id = vendor_id;
                entry.device_id = static_cast<uint16_t>(id >> 16U);
                entry.class_code = class_rev >> 8U;
                entry.header_type = static_cast<uint8_t>((header >> 16U) & 0xffU);
                entry.command = static_cast<uint16_t>(command_status & 0xffffU);
                for (uint64_t bar = 0; bar < 6; bar++) {
                    entry.bars[bar] = {};
                }
                if ((entry.header_type & 0x7fU) == 0) {
                    for (uint64_t bar = 0; bar < 6;) {
                        const uint8_t offset = static_cast<uint8_t>(0x10U + bar * 4U);
                        const uint32_t original = read32(static_cast<uint8_t>(bus),
                                                         static_cast<uint8_t>(device),
                                                         static_cast<uint8_t>(function),
                                                         offset);
                        if (original == 0) {
                            bar++;
                            continue;
                        }
                        const bool is_io = (original & 1U) != 0;
                        if (is_io) {
                            write32(static_cast<uint8_t>(bus),
                                    static_cast<uint8_t>(device),
                                    static_cast<uint8_t>(function),
                                    offset, 0xfffffffcU);
                            const uint32_t mask = read32(static_cast<uint8_t>(bus),
                                                         static_cast<uint8_t>(device),
                                                         static_cast<uint8_t>(function),
                                                         offset);
                            write32(static_cast<uint8_t>(bus),
                                    static_cast<uint8_t>(device),
                                    static_cast<uint8_t>(function),
                                    offset, original);
                            const uint32_t aligned_mask = mask & 0xfffffffcU;
                            const uint64_t size = aligned_mask == 0 ? 0 :
                                                  static_cast<uint64_t>((~aligned_mask) + 1U);
                            entry.bars[bar].address = original & 0xfffffffcU;
                            entry.bars[bar].size = size;
                            entry.bars[bar].is_io = true;
                            bar++;
                            continue;
                        }
                        const bool is_64bit = (original & 0x6U) == 0x4U;
                        const bool prefetchable = (original & 0x8U) != 0;
                        uint32_t original_high = 0;
                        if (is_64bit && bar + 1 < 6) {
                            const uint8_t high_offset =
                                static_cast<uint8_t>(offset + 4U);
                            original_high = read32(static_cast<uint8_t>(bus),
                                                   static_cast<uint8_t>(device),
                                                   static_cast<uint8_t>(function),
                                                   high_offset);
                            write32(static_cast<uint8_t>(bus),
                                    static_cast<uint8_t>(device),
                                    static_cast<uint8_t>(function),
                                    offset, 0xffffffffU);
                            write32(static_cast<uint8_t>(bus),
                                    static_cast<uint8_t>(device),
                                    static_cast<uint8_t>(function),
                                    high_offset, 0xffffffffU);
                            const uint32_t low_mask = read32(static_cast<uint8_t>(bus),
                                                             static_cast<uint8_t>(device),
                                                             static_cast<uint8_t>(function),
                                                             offset);
                            const uint32_t high_mask = read32(static_cast<uint8_t>(bus),
                                                              static_cast<uint8_t>(device),
                                                              static_cast<uint8_t>(function),
                                                              high_offset);
                            write32(static_cast<uint8_t>(bus),
                                    static_cast<uint8_t>(device),
                                    static_cast<uint8_t>(function),
                                    offset, original);
                            write32(static_cast<uint8_t>(bus),
                                    static_cast<uint8_t>(device),
                                    static_cast<uint8_t>(function),
                                    high_offset, original_high);
                            uint64_t mask =
                                (static_cast<uint64_t>(high_mask) << 32U) |
                                (low_mask & 0xfffffff0U);
                            uint64_t size = mask == 0 ? 0 :
                                            static_cast<uint64_t>((~mask) + 1U);
                            entry.bars[bar].address =
                                (static_cast<uint64_t>(original_high) << 32U) |
                                (original & 0xfffffff0U);
                            entry.bars[bar].size = size;
                            entry.bars[bar].is_64bit = true;
                            entry.bars[bar].prefetchable = prefetchable;
                            entry.bars[bar + 1] = entry.bars[bar];
                            bar += 2;
                            continue;
                        }
                        write32(static_cast<uint8_t>(bus),
                                static_cast<uint8_t>(device),
                                static_cast<uint8_t>(function),
                                offset, 0xffffffffU);
                        const uint32_t mask = read32(static_cast<uint8_t>(bus),
                                                     static_cast<uint8_t>(device),
                                                     static_cast<uint8_t>(function),
                                                     offset);
                        write32(static_cast<uint8_t>(bus),
                                static_cast<uint8_t>(device),
                                static_cast<uint8_t>(function),
                                offset, original);
                        const uint32_t aligned_mask = mask & 0xfffffff0U;
                        const uint64_t size = aligned_mask == 0 ? 0 :
                                              static_cast<uint64_t>((~aligned_mask) + 1U);
                        entry.bars[bar].address = original & 0xfffffff0U;
                        entry.bars[bar].size = size;
                        entry.bars[bar].prefetchable = prefetchable;
                        bar++;
                    }
                }
            }
        }
    }
    log_info("pci: enumeration complete.");
    return true;
}

uint64_t pci_device_count(void) {
    return g_ready ? g_device_count : 0;
}

bool pci_get_device(uint64_t index, pci_device *out_device) {
    if (!g_ready || out_device == 0 || index >= g_device_count) {
        return false;
    }
    *out_device = g_devices[index];
    return true;
}

uint32_t pci_config_read32(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset) {
    return read32(bus, device, function, offset);
}

void pci_config_write32(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset, uint32_t value) {
    write32(bus, device, function, offset, value);
}

bool pci_get_bar(const pci_device *device, uint8_t index, pci_bar *out_bar) {
    if (device == 0 || out_bar == 0 || index >= 6) return false;
    if (device->bars[index].size == 0 && device->bars[index].address == 0) return false;
    *out_bar = device->bars[index];
    return true;
}

bool pci_register_driver(const pci_driver *driver) {
    if (!g_ready || driver == 0 || driver->probe == 0 ||
        g_driver_count >= kPciMaxDrivers) {
        return false;
    }
    for (uint64_t i = 0; i < g_driver_count; i++) {
        if (g_drivers[i].probe == driver->probe) {
            return true;
        }
    }
    g_drivers[g_driver_count++] = *driver;
    return true;
}

uint64_t pci_probe_registered_drivers(void) {
    g_probe_count = 0;
    if (!g_ready) {
        return 0;
    }
    for (uint64_t d = 0; d < g_device_count; d++) {
        for (uint64_t r = 0; r < g_driver_count; r++) {
            if (!driver_matches(g_drivers[r], g_devices[d])) {
                continue;
            }
            if (g_drivers[r].probe(&g_devices[d])) {
                g_probe_count++;
            }
        }
    }
    return g_probe_count;
}
