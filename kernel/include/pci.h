#pragma once
#include <stdint.h>

typedef struct {
    uint8_t bus, slot, func;
    uint16_t vendor, device;
    uint8_t class, subclass, prog_if;
} pci_dev_t;

uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off);
void pci_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint32_t val);
uint16_t pci_read16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off);
void pci_write16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint16_t val);
uint8_t pci_read8(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off);
void pci_write8(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint8_t val);

int pci_find(uint16_t vendor, uint16_t device, pci_dev_t *out);
int pci_find_class(uint8_t cls, uint8_t sub, int index, pci_dev_t *out);
uint32_t pci_bar(const pci_dev_t *d, int bar);
void pci_enable_bus_master(const pci_dev_t *d);
void pci_enable_io(const pci_dev_t *d);
void pci_enable_mem(const pci_dev_t *d);
