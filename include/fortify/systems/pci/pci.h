#ifndef FORTIFY_PCI_H
#define FORTIFY_PCI_H

#include <stdbool.h>
#include <stdint.h>

constexpr uint64_t kPciMaxDevices = 64;
constexpr uint64_t kPciMaxDrivers = 16;

struct pci_bar {
    uint64_t address;
    uint64_t size;
    bool is_io;
    bool is_64bit;
    bool prefetchable;
    bool reserved;
};

struct pci_device {
    uint8_t bus;
    uint8_t device;
    uint8_t function;
    uint16_t vendor_id;
    uint16_t device_id;
    uint32_t class_code;
    uint8_t header_type;
    uint16_t command;
    pci_bar bars[6];
};

typedef bool (*pci_driver_probe_t)(const pci_device *device);

struct pci_driver {
    const char *name;
    uint16_t vendor_id;
    uint16_t device_id;
    uint32_t class_code;
    uint32_t class_mask;
    pci_driver_probe_t probe;
};

bool pci_init(void);
uint64_t pci_device_count(void);
bool pci_get_device(uint64_t index, pci_device *out_device);
uint32_t pci_config_read32(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset);
void pci_config_write32(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset, uint32_t value);
bool pci_get_bar(const pci_device *device, uint8_t index, pci_bar *out_bar);
bool pci_probe_bar(pci_device *device, uint8_t index, pci_bar *out_bar);
bool pci_register_driver(const pci_driver *driver);
uint64_t pci_probe_registered_drivers(void);

#endif
