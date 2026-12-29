#include "pci.h"
#include "io.h"

#define PCI_CONFIG_ADDR 0xCF8
#define PCI_CONFIG_DATA 0xCFC

static uint32_t pci_addr(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off) {
    return 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) |
           ((uint32_t)func << 8) | (off & 0xFCu);
}

uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off) {
    outl(PCI_CONFIG_ADDR, pci_addr(bus, slot, func, off));
    return inl(PCI_CONFIG_DATA);
}

void pci_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint32_t val) {
    outl(PCI_CONFIG_ADDR, pci_addr(bus, slot, func, off));
    outl(PCI_CONFIG_DATA, val);
}

uint16_t pci_read16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off) {
    uint32_t v = pci_read32(bus, slot, func, off);
    return (uint16_t)(v >> ((off & 2) * 8));
}

void pci_write16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint16_t val) {
    uint32_t v = pci_read32(bus, slot, func, off);
    uint32_t shift = (off & 2) * 8;
    v &= ~(0xFFFFu << shift);
    v |= (uint32_t)val << shift;
    pci_write32(bus, slot, func, off, v);
}

uint8_t pci_read8(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off) {
    uint32_t v = pci_read32(bus, slot, func, off);
    return (uint8_t)(v >> ((off & 3) * 8));
}

void pci_write8(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint8_t val) {
    uint32_t v = pci_read32(bus, slot, func, off);
    uint32_t shift = (off & 3) * 8;
    v &= ~(0xFFu << shift);
    v |= (uint32_t)val << shift;
    pci_write32(bus, slot, func, off, v);
}

static int pci_probe(uint8_t bus, uint8_t slot, uint8_t func, pci_dev_t *out) {
    uint32_t id = pci_read32(bus, slot, func, 0x00);
    uint16_t vendor = (uint16_t)(id & 0xFFFF);
    if (vendor == 0xFFFF) return 0;
    if (out) {
        out->bus = bus;
        out->slot = slot;
        out->func = func;
        out->vendor = vendor;
        out->device = (uint16_t)(id >> 16);
        uint32_t classreg = pci_read32(bus, slot, func, 0x08);
        out->class = (uint8_t)(classreg >> 24);
        out->subclass = (uint8_t)(classreg >> 16);
        out->prog_if = (uint8_t)(classreg >> 8);
    }
    return 1;
}

int pci_find(uint16_t vendor, uint16_t device, pci_dev_t *out) {
    for (int bus = 0; bus < 256; bus++) {
        for (int slot = 0; slot < 32; slot++) {
            uint32_t id = pci_read32((uint8_t)bus, (uint8_t)slot, 0, 0x00);
            if ((uint16_t)(id & 0xFFFF) == 0xFFFF) continue;
            for (int func = 0; func < 8; func++) {
                pci_dev_t d;
                if (!pci_probe((uint8_t)bus, (uint8_t)slot, (uint8_t)func, &d)) continue;
                if (d.vendor == vendor && d.device == device) {
                    if (out) *out = d;
                    return 1;
                }
                if (func == 0 && !(pci_read8((uint8_t)bus, (uint8_t)slot, 0, 0x0E) & 0x80)) break;
            }
        }
    }
    return 0;
}

int pci_find_class(uint8_t cls, uint8_t sub, int index, pci_dev_t *out) {
    int seen = 0;
    for (int bus = 0; bus < 256; bus++) {
        for (int slot = 0; slot < 32; slot++) {
            uint32_t id = pci_read32((uint8_t)bus, (uint8_t)slot, 0, 0x00);
            if ((uint16_t)(id & 0xFFFF) == 0xFFFF) continue;
            int maxf = (pci_read8((uint8_t)bus, (uint8_t)slot, 0, 0x0E) & 0x80) ? 8 : 1;
            for (int func = 0; func < maxf; func++) {
                pci_dev_t d;
                if (!pci_probe((uint8_t)bus, (uint8_t)slot, (uint8_t)func, &d)) continue;
                if (d.class == cls && (sub == 0xFF || d.subclass == sub)) {
                    if (seen == index) {
                        if (out) *out = d;
                        return 1;
                    }
                    seen++;
                }
            }
        }
    }
    return 0;
}

uint32_t pci_bar(const pci_dev_t *d, int bar) {
    uint32_t raw = pci_read32(d->bus, d->slot, d->func, (uint8_t)(0x10 + bar * 4));
    if (raw & 1u) return raw & ~3u;
    return raw & ~0xFu;
}

void pci_enable_bus_master(const pci_dev_t *d) {
    uint16_t cmd = pci_read16(d->bus, d->slot, d->func, 0x04);
    cmd |= 0x0007; /* I/O + memory + bus master */
    pci_write16(d->bus, d->slot, d->func, 0x04, cmd);
}

void pci_enable_io(const pci_dev_t *d) {
    uint16_t cmd = pci_read16(d->bus, d->slot, d->func, 0x04);
    pci_write16(d->bus, d->slot, d->func, 0x04, (uint16_t)(cmd | 0x0001));
}

void pci_enable_mem(const pci_dev_t *d) {
    uint16_t cmd = pci_read16(d->bus, d->slot, d->func, 0x04);
    pci_write16(d->bus, d->slot, d->func, 0x04, (uint16_t)(cmd | 0x0002));
}
