/* pci.c - PCI 配置空间访问、总线枚举与 BAR 解析 */
#include "pci.h"
#include "io.h"
#include "kernel.h"
#include "lib.h"

static pci_device_t pci_devices[PCI_MAX_DEVICES];
static int pci_device_count;
static int pci_scan_depth;
static uint8_t pci_bus_seen[256];

uint32_t pci_read32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) {
    uint32_t address = 0x80000000u |
                       ((uint32_t)bus << 16) |
                       ((uint32_t)dev << 11) |
                       ((uint32_t)fn << 8) |
                       (uint32_t)(off & 0xFC);
    outl(PCI_CONFIG_ADDR, address);
    return inl(PCI_CONFIG_DATA);
}

uint16_t pci_read16(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) {
    uint32_t v = pci_read32(bus, dev, fn, (uint8_t)(off & 0xFC));
    return (uint16_t)(v >> ((off & 2) * 8));
}

uint8_t pci_read8(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) {
    uint32_t v = pci_read32(bus, dev, fn, (uint8_t)(off & 0xFC));
    return (uint8_t)(v >> ((off & 3) * 8));
}

void pci_write32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t value) {
    uint32_t address = 0x80000000u |
                       ((uint32_t)bus << 16) |
                       ((uint32_t)dev << 11) |
                       ((uint32_t)fn << 8) |
                       (uint32_t)(off & 0xFC);
    outl(PCI_CONFIG_ADDR, address);
    outl(PCI_CONFIG_DATA, value);
}

static void pci_add_device(uint8_t bus, uint8_t dev, uint8_t fn) {
    if (pci_device_count >= PCI_MAX_DEVICES) return;

    pci_device_t* d = &pci_devices[pci_device_count];
    memset(d, 0, sizeof(*d));

    d->bus  = bus;
    d->dev  = dev;
    d->fn   = fn;
    d->vendor = pci_read16(bus, dev, fn, 0x00);
    d->device = pci_read16(bus, dev, fn, 0x02);
    d->revision = pci_read8(bus, dev, fn, 0x08);
    d->prog_if  = pci_read8(bus, dev, fn, 0x09);
    d->subclass = pci_read8(bus, dev, fn, 0x0A);
    d->class_code = pci_read8(bus, dev, fn, 0x0B);
    d->header_type = pci_read8(bus, dev, fn, 0x0E);
    d->irq_line = pci_read8(bus, dev, fn, 0x3C);
    d->irq_pin  = pci_read8(bus, dev, fn, 0x3D);

    for (int i = 0; i < 6; i++) {
        d->bar[i] = pci_read32(bus, dev, fn, (uint8_t)(0x10 + i * 4));
    }

    pci_device_count++;
}

static void pci_scan_bus(uint8_t bus) {
    if (pci_scan_depth > 8) return;
    if (pci_bus_seen[bus]) return;
    pci_bus_seen[bus] = 1;
    pci_scan_depth++;

    for (uint8_t dev = 0; dev < 32; dev++) {
        uint16_t vendor0 = pci_read16(bus, dev, 0, 0x00);
        if (vendor0 == 0xFFFF) continue;

        uint8_t header0 = pci_read8(bus, dev, 0, 0x0E);
        int functions = (header0 & 0x80) ? 8 : 1;

        for (uint8_t fn = 0; fn < (uint8_t)functions; fn++) {
            uint16_t vendor = pci_read16(bus, dev, fn, 0x00);
            if (vendor == 0xFFFF) continue;

            pci_add_device(bus, dev, fn);

            uint8_t header = pci_read8(bus, dev, fn, 0x0E);
            if ((header & 0x7F) == 0x01) {
                uint8_t secondary = pci_read8(bus, dev, fn, 0x19);
                if (secondary != bus && secondary != 0) {
                    pci_scan_bus(secondary);
                }
            }
        }
    }

    pci_scan_depth--;
}

int pci_init(void) {
    pci_device_count = 0;
    pci_scan_depth = 0;
    memset(pci_bus_seen, 0, sizeof(pci_bus_seen));

    if (pci_read32(0, 0, 0, 0) == 0xFFFFFFFFu) return -1;

    pci_scan_bus(0);
    return pci_device_count > 0 ? 0 : -1;
}

int pci_count(void) {
    return pci_device_count;
}

const pci_device_t* pci_get(int index) {
    if (index < 0 || index >= pci_device_count) return 0;
    return &pci_devices[index];
}

int pci_find_class(uint8_t class_code, uint8_t subclass, pci_device_t* out) {
    for (int i = 0; i < pci_device_count; i++) {
        if (pci_devices[i].class_code == class_code &&
            (subclass == 0xFF || pci_devices[i].subclass == subclass)) {
            if (out) *out = pci_devices[i];
            return i;
        }
    }
    return -1;
}

uint64_t pci_bar_address(const pci_device_t* d, int bar) {
    if (!d || bar < 0 || bar > 5) return 0;

    uint32_t value = d->bar[bar];
    if (value == 0 || value == 0xFFFFFFFFu) return 0;

    if (value & 1u) {
        return (uint64_t)(value & ~0x3u);
    }

    uint64_t address = (uint64_t)(value & ~0xFu);
    uint32_t type = (value >> 1) & 0x3u;
    if (type == 2 && bar < 5) {
        address |= (uint64_t)(d->bar[bar + 1] & ~0xFu) << 32;
    }
    return address;
}

const char* pci_class_name(uint8_t class_code, uint8_t subclass) {
    switch (class_code) {
        case 0x00: return "Unclassified";
        case 0x01:
            switch (subclass) {
                case 0x01: return "IDE controller";
                case 0x06: return "SATA controller";
                case 0x08: return "NVM controller";
                default:   return "Mass storage";
            }
        case 0x02:
            switch (subclass) {
                case 0x00: return "Ethernet controller";
                default:   return "Network controller";
            }
        case 0x03:
            switch (subclass) {
                case 0x00: return "VGA controller";
                default:   return "Display controller";
            }
        case 0x04: return "Multimedia device";
        case 0x05: return "Memory controller";
        case 0x06:
            switch (subclass) {
                case 0x00: return "Host bridge";
                case 0x01: return "ISA bridge";
                case 0x04: return "PCI bridge";
                default:   return "Bridge";
            }
        case 0x07: return "Communication controller";
        case 0x08: return "System peripheral";
        case 0x09: return "Input device";
        case 0x0A: return "Docking station";
        case 0x0B: return "Processor";
        case 0x0C:
            switch (subclass) {
                case 0x03: return "USB controller";
                default:   return "Serial bus controller";
            }
        case 0x0D: return "Wireless controller";
        case 0x0E: return "Intelligent I/O";
        case 0x0F: return "Satellite device";
        case 0x10: return "Encryption controller";
        case 0x11: return "Signal processing";
        case 0x12: return "Processing accelerator";
        case 0x13: return "Non-essential device";
        default:   return "Unknown class";
    }
}

void pci_print_devices(void) {
    if (pci_device_count == 0) {
        kprintf("PCI: no devices found\n");
        return;
    }

    kprintf("PCI: %d device(s)\n", pci_device_count);
    kprintf("BUS:DEV.FN VENDOR:DEVICE CLASS  IRQ  DESCRIPTION\n");
    for (int i = 0; i < pci_device_count; i++) {
        const pci_device_t* d = &pci_devices[i];
        kprintf("%02x:%02x.%x  %04x:%04x     %02x.%02x %3u  %s\n",
                (unsigned int)d->bus,
                (unsigned int)d->dev,
                (unsigned int)d->fn,
                (unsigned int)d->vendor,
                (unsigned int)d->device,
                (unsigned int)d->class_code,
                (unsigned int)d->subclass,
                (unsigned int)d->irq_line,
                pci_class_name(d->class_code, d->subclass));
    }

    for (int i = 0; i < pci_device_count; i++) {
        const pci_device_t* d = &pci_devices[i];
        int printed = 0;
        for (int b = 0; b < 6; b++) {
            uint64_t addr = pci_bar_address(d, b);
            if (!addr) continue;
            if (!(d->bar[b] & 1u) && ((d->bar[b] >> 1) & 0x3u) == 2) b++;
            if (!printed) {
                kprintf("  %02x:%02x.%x BARs:", (unsigned int)d->bus,
                        (unsigned int)d->dev, (unsigned int)d->fn);
                printed = 1;
            }
            kprintf(" %d:%s0x%llx", b, (d->bar[b] & 1u) ? "io" : "mem",
                    (unsigned long long)addr);
        }
        if (printed) kprintf("\n");
    }
}
