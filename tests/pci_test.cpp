#include "fortify/systems/pci/pci.h"

#include <cassert>
#include <cstdio>
#include <unordered_map>

namespace {
struct key {
    uint8_t bus, device, function, offset;
    bool operator==(const key &other) const {
        return bus == other.bus && device == other.device &&
               function == other.function && offset == other.offset;
    }
};
struct key_hash {
    size_t operator()(const key &value) const {
        return (size_t)value.bus * 131u +
               (size_t)value.device * 17u +
               value.function * 7u + value.offset;
    }
};
std::unordered_map<key, uint32_t, key_hash> registers;

uint32_t read_value(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset) {
    const auto found = registers.find({bus, device, function, offset});
    return found == registers.end() ? 0xffffffffU : found->second;
}
}

extern "C" uint32_t fortify_pci_test_read32(uint8_t bus, uint8_t device,
                                             uint8_t function, uint8_t offset) {
    return read_value(bus, device, function, offset);
}
extern "C" void fortify_pci_test_write32(uint8_t bus, uint8_t device,
                                          uint8_t function, uint8_t offset,
                                          uint32_t value) {
    registers[{bus, device, function, offset}] = value;
}

void log_info(const char *) {}

static bool probe_called = false;
static bool test_probe(const pci_device *device) {
    probe_called = true;
    return device != nullptr && device->vendor_id == 0x1234U;
}

int main() {
    registers.clear();
    registers[{0, 1, 0, 0}] = 0x11111234U;
    registers[{0, 1, 0, 8}] = 0x12345600U;
    registers[{0, 1, 0, 4}] = 0x00000006U;
    registers[{0, 1, 0, 12}] = 0x00000000U;
    registers[{0, 1, 0, 16}] = 0xfe000000U;
    registers[{1, 2, 0, 0}] = 0x10491009U;
    registers[{1, 2, 0, 8}] = 0x01080200U;
    registers[{1, 2, 0, 4}] = 0x00000007U;
    registers[{1, 2, 0, 12}] = 0x00000000U;

    assert(pci_init());
    assert(pci_device_count() == 2);
    pci_device first = {};
    assert(pci_get_device(0, &first));
    assert(first.bus == 0 && first.device == 1 && first.function == 0);
    assert(first.vendor_id == 0x1234U && first.device_id == 0x1111U);
    assert(first.class_code == 0x123456U);
    pci_bar bar = {};
    assert(pci_get_bar(&first, 0, &bar));
    assert(bar.address == 0xfe000000ULL);
    assert(bar.size == 0);
    assert(pci_probe_bar(&first, 0, &bar));
    assert(bar.address == 0xfe000000ULL);
    assert(bar.size == 0x10ULL);
    assert(pci_config_read32(0, 1, 0, 16) == 0xfe000000U);

    pci_driver driver = {
        "test",
        0x1234U,
        0xffffU,
        0U,
        0U,
        test_probe
    };
    assert(pci_register_driver(&driver));
    assert(pci_probe_registered_drivers() == 1);
    assert(probe_called);

    pci_config_write32(0, 1, 0, 4, 0x00000007U);
    assert(pci_config_read32(0, 1, 0, 4) == 0x00000007U);
    std::puts("PASS: PCI enumeration, bounded storage, driver matching, and config I/O");
}
