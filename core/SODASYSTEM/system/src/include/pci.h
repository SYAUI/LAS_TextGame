/* pci.h - PCI 配置空间访问与设备枚举 */
#ifndef SODA_PCI_H
#define SODA_PCI_H

#include "types.h"

#define PCI_MAX_DEVICES   64
#define PCI_CONFIG_ADDR   0xCF8
#define PCI_CONFIG_DATA   0xCFC

typedef struct {
    uint8_t  bus;
    uint8_t  dev;
    uint8_t  fn;
    uint16_t vendor;
    uint16_t device;
    uint8_t  class_code;
    uint8_t  subclass;
    uint8_t  prog_if;
    uint8_t  revision;
    uint8_t  header_type;
    uint8_t  irq_line;
    uint8_t  irq_pin;
    uint32_t bar[6];
} pci_device_t;

int  pci_init(void);
int  pci_count(void);
const pci_device_t* pci_get(int index);
int  pci_find_class(uint8_t class_code, uint8_t subclass, pci_device_t* out);

uint32_t pci_read32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off);
uint16_t pci_read16(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off);
uint8_t  pci_read8(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off);
void     pci_write32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t value);

uint64_t pci_bar_address(const pci_device_t* d, int bar);
const char* pci_class_name(uint8_t class_code, uint8_t subclass);
void pci_print_devices(void);

#endif
