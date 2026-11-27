/* e1000.c - Intel e1000 网卡驱动与 DMA 收发环 */
#include "e1000.h"
#include "clock.h"
#include "idt.h"
#include "kernel.h"
#include "lib.h"
#include "net.h"
#include "pci.h"
#include "pmm.h"
#include "spinlock.h"
#include "vm.h"

#define E1000_VENDOR          0x8086
#define E1000_RX_COUNT        16
#define E1000_TX_COUNT        16
#define E1000_BUF_SIZE        2048
#define E1000_MMIO_SIZE       0x20000

#define E1000_REG_CTRL        0x0000
#define E1000_REG_STATUS      0x0008
#define E1000_REG_EERD        0x0014
#define E1000_REG_ICR         0x00C0
#define E1000_REG_IMS         0x00D0
#define E1000_REG_IMC         0x00D8
#define E1000_REG_RCTL        0x0100
#define E1000_REG_TCTL        0x0400
#define E1000_REG_RDBAL       0x2800
#define E1000_REG_RDBAH       0x2804
#define E1000_REG_RDLEN       0x2808
#define E1000_REG_RDH         0x2810
#define E1000_REG_RDT         0x2818
#define E1000_REG_TDBAL       0x3800
#define E1000_REG_TDBAH       0x3804
#define E1000_REG_TDLEN       0x3808
#define E1000_REG_TDH         0x3810
#define E1000_REG_TDT         0x3818
#define E1000_REG_RAL         0x5400
#define E1000_REG_RAH         0x5404

#define E1000_CTRL_RST        (1u << 26)
#define E1000_STATUS_LU       (1u << 1)

#define E1000_ICR_LSC         0x00000004u
#define E1000_ICR_RXDMT0      0x00000010u
#define E1000_ICR_RXO         0x00000040u
#define E1000_ICR_RXT0        0x00000080u

#define E1000_RCTL_EN         0x00000002u
#define E1000_RCTL_BAM        0x00008000u
#define E1000_RCTL_SECRC      0x04000000u

#define E1000_TCTL_EN         0x00000002u
#define E1000_TCTL_PSP        0x00000008u
#define E1000_TCTL_CT_SHIFT   4
#define E1000_TCTL_COLD_SHIFT 12

#define E1000_TX_CMD_EOP      0x01
#define E1000_TX_CMD_IFCS     0x02
#define E1000_TX_CMD_RS       0x08
#define E1000_TX_STATUS_DD    0x01

typedef struct {
    uint64_t addr;
    uint16_t length;
    uint16_t checksum;
    uint8_t  status;
    uint8_t  errors;
    uint16_t special;
} __attribute__((packed)) e1000_rx_desc_t;

typedef struct {
    uint64_t addr;
    uint16_t length;
    uint8_t  cso;
    uint8_t  cmd;
    uint8_t  status;
    uint8_t  css;
    uint16_t special;
} __attribute__((packed)) e1000_tx_desc_t;

static volatile uint32_t* e1000_mmio;
static net_device_t* e1000_device;
static int e1000_available;
static int e1000_irq_line;
static volatile uint32_t e1000_irq_total;

static e1000_rx_desc_t* rx_ring;
static e1000_tx_desc_t* tx_ring;
static uint64_t rx_ring_phys;
static uint64_t tx_ring_phys;
static uint8_t* rx_buffers[E1000_RX_COUNT];
static uint64_t rx_buffer_phys[E1000_RX_COUNT];
static uint8_t* tx_buffers[E1000_TX_COUNT];
static uint64_t tx_buffer_phys[E1000_TX_COUNT];
static uint32_t rx_cur;
static uint32_t tx_cur;
static spinlock_t rx_lock = SPINLOCK_INIT;

static uint64_t frame_store[48];
static int frame_count;

static uint32_t e1000_read(uint32_t reg) {
    return e1000_mmio[reg / 4];
}

static void e1000_write(uint32_t reg, uint32_t value) {
    e1000_mmio[reg / 4] = value;
    mb();
}

static uint64_t e1000_alloc_frame(void) {
    if (frame_count >= (int)(sizeof(frame_store) / sizeof(frame_store[0]))) return 0;
    uint64_t frame = pmm_alloc_frame();
    if (!frame) return 0;
    memset((void*)(uintptr_t)frame, 0, 4096);
    frame_store[frame_count++] = frame;
    return frame;
}

static void e1000_free_frames(void) {
    for (int i = 0; i < frame_count; i++) pmm_free_frame(frame_store[i]);
    frame_count = 0;
}

static uint16_t e1000_eeprom_read(uint8_t addr) {
    e1000_write(E1000_REG_EERD, ((uint32_t)addr << 8) | 1u);
    for (uint32_t i = 0; i < 10000; i++) {
        uint32_t v = e1000_read(E1000_REG_EERD);
        if (v & (1u << 4)) return (uint16_t)(v >> 16);
        clock_delay_us(10);
    }
    return 0;
}

static void e1000_read_mac(uint8_t mac[6]) {
    uint32_t ral = e1000_read(E1000_REG_RAL);
    uint32_t rah = e1000_read(E1000_REG_RAH);

    if (rah & 0x80000000u) {
        mac[0] = (uint8_t)(ral & 0xFF);
        mac[1] = (uint8_t)((ral >> 8) & 0xFF);
        mac[2] = (uint8_t)((ral >> 16) & 0xFF);
        mac[3] = (uint8_t)((ral >> 24) & 0xFF);
        mac[4] = (uint8_t)(rah & 0xFF);
        mac[5] = (uint8_t)((rah >> 8) & 0xFF);
        return;
    }

    uint16_t w0 = e1000_eeprom_read(0);
    uint16_t w1 = e1000_eeprom_read(1);
    uint16_t w2 = e1000_eeprom_read(2);
    mac[0] = (uint8_t)(w0 & 0xFF);
    mac[1] = (uint8_t)(w0 >> 8);
    mac[2] = (uint8_t)(w1 & 0xFF);
    mac[3] = (uint8_t)(w1 >> 8);
    mac[4] = (uint8_t)(w2 & 0xFF);
    mac[5] = (uint8_t)(w2 >> 8);
}

static void e1000_update_link(void) {
    if (!e1000_device) return;
    e1000_device->link_up = (e1000_read(E1000_REG_STATUS) & E1000_STATUS_LU) ? 1 : 0;
}

static void e1000_irq(regs_t* r) {
    (void)r;
    e1000_irq_total++;
    uint32_t icr = e1000_read(E1000_REG_ICR);
    if (!icr) return;

    e1000_write(E1000_REG_ICR, icr);

    if (icr & E1000_ICR_LSC) e1000_update_link();
    if (icr & (E1000_ICR_RXT0 | E1000_ICR_RXO | E1000_ICR_RXDMT0)) {
        if (e1000_device && e1000_device->poll) e1000_device->poll(e1000_device);
    }
}

static void e1000_poll(net_device_t* dev) {
    if (!e1000_available || !rx_ring) return;

    uint64_t flags = spin_lock_irqsave(&rx_lock);

    for (int n = 0; n < 32; n++) {
        e1000_rx_desc_t* desc = &rx_ring[rx_cur];
        if (!(desc->status & 1)) break;

        if (!desc->errors && desc->length >= 14 && desc->length <= E1000_BUF_SIZE) {
            net_device_rx(dev, rx_buffers[rx_cur], desc->length);
            dev->rx_packets++;
        } else {
            dev->rx_errors++;
        }

        desc->status = 0;
        e1000_write(E1000_REG_RDT, rx_cur);
        rx_cur = (rx_cur + 1) % E1000_RX_COUNT;
    }

    spin_unlock_irqrestore(&rx_lock, flags);
}

static int e1000_send(net_device_t* dev, const uint8_t* data, uint32_t len) {
    if (!e1000_available || !tx_ring || !dev) return -1;
    if (!dev->link_up) return -2;
    if (len == 0 || len > E1000_BUF_SIZE) return -3;

    uint32_t index = tx_cur;
    e1000_tx_desc_t* desc = &tx_ring[index];

    memcpy(tx_buffers[index], data, len);
    desc->addr = tx_buffer_phys[index];
    desc->length = (uint16_t)len;
    desc->cso = 0;
    desc->cmd = E1000_TX_CMD_EOP | E1000_TX_CMD_IFCS | E1000_TX_CMD_RS;
    desc->status = 0;
    desc->css = 0;
    desc->special = 0;

    wmb();
    tx_cur = (tx_cur + 1) % E1000_TX_COUNT;
    e1000_write(E1000_REG_TDT, tx_cur);

    for (uint32_t i = 0; i < 1000; i++) {
        if (desc->status & E1000_TX_STATUS_DD) {
            dev->tx_packets++;
            return 0;
        }
        clock_delay_us(100);
    }

    dev->tx_dropped++;
    return -4;
}

static int e1000_find_nic(pci_device_t* out) {
    for (int i = 0; i < pci_count(); i++) {
        const pci_device_t* d = pci_get(i);
        if (d->vendor == E1000_VENDOR && d->class_code == 0x02) {
            *out = *d;
            return 0;
        }
    }
    return -1;
}

int e1000_init(void) {
    e1000_available = 0;
    e1000_device = 0;
    e1000_irq_line = 0;
    frame_count = 0;

    pci_device_t pci;
    if (e1000_find_nic(&pci) != 0) return -1;

    uint64_t bar = pci_bar_address(&pci, 0);
    if (!bar || (pci.bar[0] & 1u)) return -2;

    uint32_t command = pci_read32(pci.bus, pci.dev, pci.fn, 0x04);
    command |= 0x0006u;
    pci_write32(pci.bus, pci.dev, pci.fn, 0x04, command);

    e1000_mmio = (volatile uint32_t*)(uintptr_t)bar;
    vm_set_uncached(bar, E1000_MMIO_SIZE);

    e1000_write(E1000_REG_IMC, 0xFFFFFFFFu);
    (void)e1000_read(E1000_REG_ICR);

    e1000_write(E1000_REG_CTRL, e1000_read(E1000_REG_CTRL) | E1000_CTRL_RST);
    for (uint32_t i = 0; i < 1000; i++) {
        if (!(e1000_read(E1000_REG_CTRL) & E1000_CTRL_RST)) break;
        clock_delay_us(1000);
    }
    e1000_write(E1000_REG_IMC, 0xFFFFFFFFu);
    (void)e1000_read(E1000_REG_ICR);

    uint8_t mac[6];
    e1000_read_mac(mac);

    uint64_t ring_frame = e1000_alloc_frame();
    if (!ring_frame) {
        e1000_free_frames();
        return -3;
    }
    rx_ring = (e1000_rx_desc_t*)(uintptr_t)ring_frame;
    rx_ring_phys = ring_frame;

    ring_frame = e1000_alloc_frame();
    if (!ring_frame) {
        e1000_free_frames();
        return -3;
    }
    tx_ring = (e1000_tx_desc_t*)(uintptr_t)ring_frame;
    tx_ring_phys = ring_frame;

    for (int i = 0; i < E1000_RX_COUNT; i++) {
        uint64_t frame = e1000_alloc_frame();
        if (!frame) {
            e1000_free_frames();
            return -3;
        }
        rx_buffers[i] = (uint8_t*)(uintptr_t)frame;
        rx_buffer_phys[i] = frame;
    }

    for (int i = 0; i < E1000_TX_COUNT; i++) {
        uint64_t frame = e1000_alloc_frame();
        if (!frame) {
            e1000_free_frames();
            return -3;
        }
        tx_buffers[i] = (uint8_t*)(uintptr_t)frame;
        tx_buffer_phys[i] = frame;
    }

    memset(rx_ring, 0, 4096);
    memset(tx_ring, 0, 4096);

    for (int i = 0; i < E1000_RX_COUNT; i++) {
        rx_ring[i].addr = rx_buffer_phys[i];
        rx_ring[i].status = 0;
    }

    e1000_write(E1000_REG_RDBAL, (uint32_t)(rx_ring_phys & 0xFFFFFFFFu));
    e1000_write(E1000_REG_RDBAH, (uint32_t)(rx_ring_phys >> 32));
    e1000_write(E1000_REG_RDLEN, E1000_RX_COUNT * 16);
    e1000_write(E1000_REG_RDH, 0);
    e1000_write(E1000_REG_RDT, E1000_RX_COUNT - 1);

    e1000_write(E1000_REG_TDBAL, (uint32_t)(tx_ring_phys & 0xFFFFFFFFu));
    e1000_write(E1000_REG_TDBAH, (uint32_t)(tx_ring_phys >> 32));
    e1000_write(E1000_REG_TDLEN, E1000_TX_COUNT * 16);
    e1000_write(E1000_REG_TDH, 0);
    e1000_write(E1000_REG_TDT, 0);

    e1000_write(E1000_REG_RCTL,
                E1000_RCTL_EN | E1000_RCTL_BAM | E1000_RCTL_SECRC);
    e1000_write(E1000_REG_TCTL,
                E1000_TCTL_EN | E1000_TCTL_PSP |
                (0x10u << E1000_TCTL_CT_SHIFT) |
                (0x40u << E1000_TCTL_COLD_SHIFT));

    rx_cur = 0;
    tx_cur = 0;

    e1000_device = net_device_add("eth0", mac, pci.irq_line);
    if (!e1000_device) {
        e1000_free_frames();
        return -4;
    }

    e1000_device->mtu = 1500;
    e1000_device->send = e1000_send;
    e1000_device->poll = e1000_poll;
    e1000_device->priv = (void*)e1000_mmio;
    e1000_update_link();

    e1000_irq_line = pci.irq_line;
    if (e1000_irq_line > 0 && e1000_irq_line < 16) {
        irq_install_handler((uint8_t)e1000_irq_line, e1000_irq);
        irq_unmask((uint8_t)e1000_irq_line);
    }

    e1000_write(E1000_REG_IMS,
                E1000_ICR_LSC | E1000_ICR_RXT0 |
                E1000_ICR_RXO | E1000_ICR_RXDMT0);

    e1000_available = 1;
    return 0;
}

int e1000_ready(void) {
    return e1000_available;
}

uint32_t e1000_irq_count(void) {
    return e1000_irq_total;
}

void e1000_print_info(void) {
    if (!e1000_available) {
        kprintf("e1000: not available\n");
        return;
    }

    kprintf("e1000: irq=%d irqs=%u link=%d rx=%llu tx=%llu drop=%llu err=%llu\n",
            e1000_irq_line,
            (unsigned int)e1000_irq_total,
            e1000_device ? e1000_device->link_up : 0,
            e1000_device ? (unsigned long long)e1000_device->rx_packets : 0ULL,
            e1000_device ? (unsigned long long)e1000_device->tx_packets : 0ULL,
            e1000_device ? (unsigned long long)e1000_device->rx_dropped : 0ULL,
            e1000_device ? (unsigned long long)e1000_device->rx_errors : 0ULL);
}
