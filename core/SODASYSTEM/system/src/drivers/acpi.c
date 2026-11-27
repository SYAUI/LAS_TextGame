/* acpi.c - RSDP/XSDT/FADT/MADT/DSDT 解析与电源控制 */
#include "acpi.h"
#include "clock.h"
#include "io.h"
#include "kernel.h"
#include "lib.h"
#include "vm.h"

#define ACPI_MAX_TABLES 24

#define ACPI_FADT_DSDT          0x28
#define ACPI_FADT_SCI_INT       0x2E
#define ACPI_FADT_SMI_CMD       0x32
#define ACPI_FADT_ACPI_ENABLE   0x34
#define ACPI_FADT_PM1A_EVT      0x38
#define ACPI_FADT_PM1B_EVT      0x3C
#define ACPI_FADT_PM1A_CNT      0x40
#define ACPI_FADT_PM1B_CNT      0x44
#define ACPI_FADT_PM_TMR        0x4C
#define ACPI_FADT_PM1_EVT_LEN   0x58
#define ACPI_FADT_PM1_CNT_LEN   0x59
#define ACPI_FADT_PM_TMR_LEN    0x5B
#define ACPI_FADT_RESET_REG     0x70
#define ACPI_FADT_RESET_VALUE   0x7C
#define ACPI_FADT_X_DSDT        0x90
#define ACPI_FADT_X_PM1A_CNT    0xB4

#define ACPI_PM_TMR_HZ          3579545u

typedef struct {
    char     signature[4];
    uint32_t length;
    uint8_t  revision;
    uint8_t  checksum;
    char     oem_id[6];
    char     oem_table_id[8];
    uint32_t oem_revision;
    char     creator_id[4];
    uint32_t creator_revision;
} __attribute__((packed)) acpi_sdt_t;

typedef struct {
    char     signature[8];
    uint8_t  checksum;
    char     oem_id[6];
    uint8_t  revision;
    uint32_t rsdt_address;
    uint32_t length;
    uint64_t xsdt_address;
    uint8_t  extended_checksum;
    uint8_t  reserved[3];
} __attribute__((packed)) acpi_rsdp_t;

typedef struct {
    uint8_t  address_space;
    uint8_t  bit_width;
    uint8_t  bit_offset;
    uint8_t  access_size;
    uint64_t address;
} __attribute__((packed)) acpi_gas_t;

static int       acpi_available;
static uint64_t  rsdp_address;
static uint8_t   rsdp_revision;
static acpi_sdt_t* acpi_tables[ACPI_MAX_TABLES];
static uint32_t  acpi_table_total;

static acpi_sdt_t* fadt_table;
static acpi_sdt_t* madt_table;
static acpi_sdt_t* hpet_table;
static uint8_t*    dsdt_pointer;
static uint32_t    dsdt_length;

static uint64_t  hpet_address;
static uint32_t  hpet_period_fs;
static uint64_t  lapic_address;
static uint64_t  ioapic_address;
static uint8_t   ioapic_id;
static uint32_t  ioapic_gsi_base;
static uint32_t  cpu_count;
static uint8_t   cpu_apic_ids[ACPI_MAX_CPUS];

static acpi_iso_t iso_table[ACPI_MAX_ISO];

static uint16_t  pm1a_event_block;
static uint16_t  pm1b_event_block;
static uint16_t  pm1a_control_block;
static uint16_t  pm1b_control_block;
static uint8_t   pm1a_control_length;
static uint16_t  pm_timer_block;
static uint8_t   pm_timer_length;
static uint8_t   sci_interrupt;
static uint8_t   smi_command;
static uint8_t   acpi_enable_value;
static uint8_t   reset_space;
static uint8_t   reset_bit_width;
static uint8_t   reset_offset;
static uint64_t  reset_address;
static uint8_t   reset_value;
static uint32_t  s5_slp_typ;

static uint32_t read_u32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t read_u64(const uint8_t* p) {
    return (uint64_t)read_u32(p) | ((uint64_t)read_u32(p + 4) << 32);
}

static int table_checksum_ok(const uint8_t* p, uint32_t len) {
    uint8_t sum = 0;
    for (uint32_t i = 0; i < len; i++) sum = (uint8_t)(sum + p[i]);
    return sum == 0;
}

static int signature_match(const char* sig, const char* want) {
    for (int i = 0; i < 4; i++) {
        if (sig[i] != want[i]) return 0;
    }
    return 1;
}

static acpi_sdt_t* find_table(const char* sig) {
    for (uint32_t i = 0; i < acpi_table_total; i++) {
        if (signature_match(acpi_tables[i]->signature, sig)) {
            return acpi_tables[i];
        }
    }
    return 0;
}

static int valid_pointer(uint64_t addr) {
    return addr >= 0x1000 && addr < 0x100000000ULL;
}

static const acpi_rsdp_t* scan_rsdp(void) {
    uint16_t ebda_segment = *(volatile uint16_t*)(uintptr_t)0x40E;
    uint64_t ebda = (uint64_t)ebda_segment << 4;
    uint64_t starts[2];
    uint32_t sizes[2];
    uint32_t count = 0;

    if (ebda >= 0x400 && ebda < 0xA0000) {
        starts[count] = ebda;
        sizes[count] = 1024;
        count++;
    }
    starts[count] = 0xE0000;
    sizes[count] = 0x20000;
    count++;

    for (uint32_t s = 0; s < count; s++) {
        for (uint64_t addr = starts[s]; addr + 20 < starts[s] + sizes[s]; addr += 16) {
            const char* p = (const char*)(uintptr_t)addr;
            if (p[0] != 'R' || p[1] != 'S' || p[2] != 'D' ||
                p[3] != ' ' || p[4] != 'P' || p[5] != 'T' ||
                p[6] != 'R' || p[7] != ' ') {
                continue;
            }
            const acpi_rsdp_t* rsdp = (const acpi_rsdp_t*)(uintptr_t)addr;
            if (!table_checksum_ok((const uint8_t*)rsdp, 20)) continue;
            if (rsdp->revision >= 2) {
                if (rsdp->length < 36) continue;
                if (!table_checksum_ok((const uint8_t*)rsdp, 36)) continue;
            }
            return rsdp;
        }
    }
    return 0;
}

static void collect_tables(const acpi_rsdp_t* rsdp) {
    acpi_table_total = 0;

    if (rsdp->revision >= 2 && rsdp->xsdt_address && valid_pointer(rsdp->xsdt_address)) {
        const acpi_sdt_t* xsdt = (const acpi_sdt_t*)(uintptr_t)rsdp->xsdt_address;
        if (signature_match(xsdt->signature, "XSDT") &&
            xsdt->length >= sizeof(acpi_sdt_t) &&
            table_checksum_ok((const uint8_t*)xsdt, xsdt->length)) {
            uint32_t entries = (xsdt->length - sizeof(acpi_sdt_t)) / 8;
            const uint8_t* p = (const uint8_t*)xsdt + sizeof(acpi_sdt_t);
            for (uint32_t i = 0; i < entries && acpi_table_total < ACPI_MAX_TABLES; i++) {
                uint64_t addr = read_u64(p + i * 8);
                if (!valid_pointer(addr)) continue;
                acpi_sdt_t* t = (acpi_sdt_t*)(uintptr_t)addr;
                if (t->length < sizeof(acpi_sdt_t) || t->length > 0x100000) continue;
                if (!table_checksum_ok((const uint8_t*)t, t->length)) continue;
                acpi_tables[acpi_table_total++] = t;
            }
            return;
        }
    }

    if (rsdp->rsdt_address && valid_pointer(rsdp->rsdt_address)) {
        const acpi_sdt_t* rsdt = (const acpi_sdt_t*)(uintptr_t)rsdp->rsdt_address;
        if (signature_match(rsdt->signature, "RSDT") &&
            rsdt->length >= sizeof(acpi_sdt_t) &&
            table_checksum_ok((const uint8_t*)rsdt, rsdt->length)) {
            uint32_t entries = (rsdt->length - sizeof(acpi_sdt_t)) / 4;
            const uint8_t* p = (const uint8_t*)rsdt + sizeof(acpi_sdt_t);
            for (uint32_t i = 0; i < entries && acpi_table_total < ACPI_MAX_TABLES; i++) {
                uint64_t addr = read_u32(p + i * 4);
                if (!valid_pointer(addr)) continue;
                acpi_sdt_t* t = (acpi_sdt_t*)(uintptr_t)addr;
                if (t->length < sizeof(acpi_sdt_t) || t->length > 0x100000) continue;
                if (!table_checksum_ok((const uint8_t*)t, t->length)) continue;
                acpi_tables[acpi_table_total++] = t;
            }
        }
    }
}

static void parse_gas(const uint8_t* p, uint64_t* address,
                      uint8_t* space, uint8_t* bit_width, uint8_t* bit_offset) {
    *space      = p[0];
    *bit_width  = p[1];
    *bit_offset = p[2];
    *address    = read_u64(p + 4);
}

static void parse_fadt(void) {
    fadt_table = find_table("FACP");
    if (!fadt_table) return;

    const uint8_t* f = (const uint8_t*)fadt_table;
    uint32_t len = fadt_table->length;

    uint64_t x_address = 0;
    uint8_t  x_space = 0, x_width = 0, x_offset = 0;

    if (len >= ACPI_FADT_X_PM1A_CNT + 12) {
        parse_gas(f + ACPI_FADT_X_PM1A_CNT, &x_address, &x_space, &x_width, &x_offset);
    }

    if (len >= ACPI_FADT_PM1A_EVT + 4) {
        pm1a_event_block = (uint16_t)read_u32(f + ACPI_FADT_PM1A_EVT);
        pm1b_event_block = (uint16_t)read_u32(f + ACPI_FADT_PM1B_EVT);
    }
    if (len >= ACPI_FADT_PM1A_CNT + 8) {
        pm1a_control_block = (uint16_t)read_u32(f + ACPI_FADT_PM1A_CNT);
        pm1b_control_block = (uint16_t)read_u32(f + ACPI_FADT_PM1B_CNT);
    }
    if (x_address && x_space == 1 && x_width >= 16) {
        pm1a_control_block = (uint16_t)x_address;
    }
    if (len >= ACPI_FADT_PM1_EVT_LEN + 1) {
        pm1a_control_length = f[ACPI_FADT_PM1_CNT_LEN];
    }
    if (len >= ACPI_FADT_PM_TMR + 4) {
        pm_timer_block = (uint16_t)read_u32(f + ACPI_FADT_PM_TMR);
    }
    if (len >= ACPI_FADT_PM_TMR_LEN + 1) {
        pm_timer_length = f[ACPI_FADT_PM_TMR_LEN];
    }
    if (len >= ACPI_FADT_SCI_INT + 2) {
        sci_interrupt = (uint8_t)read_u32(f + ACPI_FADT_SCI_INT);
    }
    if (len >= ACPI_FADT_ACPI_ENABLE + 1) {
        smi_command       = f[ACPI_FADT_SMI_CMD];
        acpi_enable_value = f[ACPI_FADT_ACPI_ENABLE];
    }
    if (len >= ACPI_FADT_RESET_VALUE + 1) {
        parse_gas(f + ACPI_FADT_RESET_REG, &reset_address,
                  &reset_space, &reset_bit_width, &reset_offset);
        reset_value = f[ACPI_FADT_RESET_VALUE];
        if (reset_bit_width == 0) reset_address = 0;
    }

    uint64_t dsdt_addr = 0;
    if (len >= ACPI_FADT_X_DSDT + 12) {
        parse_gas(f + ACPI_FADT_X_DSDT, &dsdt_addr, &x_space, &x_width, &x_offset);
    }
    if (!valid_pointer(dsdt_addr) && len >= ACPI_FADT_DSDT + 4) {
        dsdt_addr = read_u32(f + ACPI_FADT_DSDT);
    }
    if (valid_pointer(dsdt_addr)) {
        acpi_sdt_t* dsdt = (acpi_sdt_t*)(uintptr_t)dsdt_addr;
        if (signature_match(dsdt->signature, "DSDT") &&
            dsdt->length >= sizeof(acpi_sdt_t) &&
            table_checksum_ok((const uint8_t*)dsdt, dsdt->length)) {
            dsdt_pointer = (uint8_t*)dsdt;
            dsdt_length  = dsdt->length;
        }
    }
}

static void parse_madt(void) {
    madt_table = find_table("APIC");
    lapic_address = 0xFEE00000ULL;
    ioapic_address = 0xFEC00000ULL;
    ioapic_id = 0;
    ioapic_gsi_base = 0;

    if (!madt_table) return;

    const uint8_t* m = (const uint8_t*)madt_table;
    uint32_t len = madt_table->length;
    if (len >= 0x2C) {
        uint32_t addr = read_u32(m + 0x24);
        if (addr) lapic_address = addr;
    }

    uint32_t off = 0x2C;
    while (off + 2 <= len) {
        uint8_t type = m[off];
        uint8_t elen = m[off + 1];
        if (elen == 0 || off + elen > len) break;

        if (type == 0 && elen >= 8) {
            uint32_t flags = read_u32(m + off + 4);
            if (flags & 1) {
                if (cpu_count < ACPI_MAX_CPUS) {
                    cpu_apic_ids[cpu_count] = m[off + 3];
                }
                cpu_count++;
            }
        } else if (type == 1 && elen >= 12) {
            ioapic_id       = m[off + 2];
            ioapic_address  = read_u32(m + off + 4);
            ioapic_gsi_base = read_u32(m + off + 8);
        } else if (type == 2 && elen >= 10) {
            uint8_t bus    = m[off + 2];
            uint8_t source = m[off + 3];
            uint32_t gsi   = read_u32(m + off + 4);
            uint16_t flags = (uint16_t)(m[off + 8] | ((uint16_t)m[off + 9] << 8));
            if (bus == 0 && source < ACPI_MAX_ISO) {
                iso_table[source].present = 1;
                iso_table[source].source  = source;
                iso_table[source].gsi     = gsi;
                iso_table[source].flags   = flags;
            }
        } else if (type == 5 && elen >= 12) {
            lapic_address = read_u64(m + off + 4);
        }

        off += elen;
    }
}

/* ---------- AML 辅助 ---------- */
static uint32_t aml_pkg_length(const uint8_t* p, uint32_t* used) {
    uint8_t first = p[0];
    uint32_t follow = (uint32_t)(first >> 6);
    if (follow == 0) {
        *used = 1;
        return (uint32_t)(first & 0x3F);
    }
    uint32_t len = (uint32_t)(first & 0x0F);
    for (uint32_t i = 0; i < follow; i++) {
        len |= (uint32_t)p[1 + i] << (4 + 8 * i);
    }
    *used = 1 + follow;
    return len;
}

static uint32_t aml_integer(const uint8_t* p, uint32_t* used) {
    switch (p[0]) {
        case 0x00: *used = 1; return 0;
        case 0x01: *used = 1; return 1;
        case 0x0A: *used = 2; return p[1];
        case 0x0B: *used = 3; return (uint32_t)p[1] | ((uint32_t)p[2] << 8);
        case 0x0C: *used = 5; return read_u32(p + 1);
        case 0x0E: *used = 9; return (uint32_t)read_u64(p + 1);
        default:   *used = 1; return 0;
    }
}

static int find_s5_in(const uint8_t* data, uint32_t length, uint32_t* value) {
    if (!data || length < 24) return 0;

    for (uint32_t i = 0; i + 20 < length; i++) {
        if (data[i]     != 0x5F || data[i + 1] != 0x53 ||
            data[i + 2] != 0x35 || data[i + 3] != 0x5F) {
            continue;
        }

        const uint8_t* p = data + i + 4;
        const uint8_t* end = data + length;

        if (p >= end || *p != 0x12) continue;
        p++;

        if (p + 4 > end) continue;
        uint32_t used = 0;
        (void)aml_pkg_length(p, &used);
        p += used;

        if (p >= end || *p < 1) continue;
        p++;

        if (p + 9 > end) continue;
        uint32_t v = aml_integer(p, &used);
        if (v <= 7) {
            *value = v;
            return 1;
        }
    }

    return 0;
}

static void parse_s5(void) {
    uint32_t value = 0;

    s5_slp_typ = 5;

    if (dsdt_pointer && find_s5_in(dsdt_pointer, dsdt_length, &value)) {
        s5_slp_typ = value;
        return;
    }

    for (uint32_t i = 0; i < acpi_table_total; i++) {
        if (signature_match(acpi_tables[i]->signature, "SSDT") &&
            find_s5_in((const uint8_t*)acpi_tables[i],
                       acpi_tables[i]->length, &value)) {
            s5_slp_typ = value;
            return;
        }
    }
}

/* ---------- 对外接口 ---------- */
int acpi_init(void) {
    acpi_available = 0;
    acpi_table_total = 0;
    fadt_table = 0;
    madt_table = 0;
    hpet_table = 0;
    dsdt_pointer = 0;
    dsdt_length = 0;
    hpet_address = 0;
    hpet_period_fs = 0;
    cpu_count = 0;
    memset(cpu_apic_ids, 0, sizeof(cpu_apic_ids));
    s5_slp_typ = 5;
    memset(iso_table, 0, sizeof(iso_table));

    const acpi_rsdp_t* rsdp = scan_rsdp();
    if (!rsdp) return -1;

    rsdp_address  = (uint64_t)(uintptr_t)rsdp;
    rsdp_revision = rsdp->revision;

    collect_tables(rsdp);
    if (acpi_table_total == 0) return -2;

    parse_fadt();
    parse_madt();
    parse_s5();

    hpet_table = find_table("HPET");
    if (hpet_table && hpet_table->length >= 0x38) {
        uint8_t gas_space = 0;
        uint8_t gas_width = 0;
        uint8_t gas_offset = 0;
        parse_gas((const uint8_t*)hpet_table + 0x28, &hpet_address,
                  &gas_space, &gas_width, &gas_offset);
        if (gas_space != 0) hpet_address = 0;
    }

    acpi_available = 1;
    return 0;
}

int acpi_ready(void) { return acpi_available; }

uint64_t acpi_hpet_base(void)      { return hpet_address; }
uint32_t acpi_hpet_period_fs(void) { return hpet_period_fs; }
uint64_t acpi_lapic_base(void)     { return lapic_address; }
uint64_t acpi_ioapic_base(void)    { return ioapic_address; }
uint8_t  acpi_ioapic_id(void)      { return ioapic_id; }
uint32_t acpi_ioapic_gsi_base(void){ return ioapic_gsi_base; }
uint32_t acpi_cpu_count(void)      { return cpu_count; }

uint8_t acpi_cpu_apic_id(uint32_t index) {
    if (index >= ACPI_MAX_CPUS || index >= cpu_count) return 0xFF;
    return cpu_apic_ids[index];
}
uint32_t acpi_s5_slp_typ(void)     { return s5_slp_typ; }
const char* acpi_fadt_signature(void) { return fadt_table ? "FACP" : "none"; }

int acpi_irq_to_gsi(uint8_t irq, uint32_t* gsi, uint16_t* flags) {
    if (irq >= ACPI_MAX_ISO) return -1;
    if (iso_table[irq].present) {
        if (gsi)   *gsi = iso_table[irq].gsi;
        if (flags) *flags = iso_table[irq].flags;
        return 0;
    }
    if (gsi)   *gsi = irq;
    if (flags) *flags = 0;
    return 0;
}

uint32_t acpi_table_count(void) { return acpi_table_total; }

const char* acpi_table_signature(uint32_t index) {
    if (index >= acpi_table_total) return "????";
    static char sig[5];
    for (int i = 0; i < 4; i++) sig[i] = acpi_tables[index]->signature[i];
    sig[4] = 0;
    return sig;
}

int acpi_enable(void) {
    if (!fadt_table || !pm1a_control_block) return -1;

    uint16_t value = inw(pm1a_control_block);
    if (value & 1) return 0;

    if (!smi_command || !acpi_enable_value) return -1;

    outb(smi_command, acpi_enable_value);
    for (uint32_t i = 0; i < 1000000; i++) {
        if (inw(pm1a_control_block) & 1) return 0;
        io_wait();
    }
    return -1;
}

uint32_t acpi_pm_timer(void) {
    if (!pm_timer_block) return 0;
    uint32_t v = inb(pm_timer_block);
    v |= (uint32_t)inb((uint16_t)(pm_timer_block + 1)) << 8;
    v |= (uint32_t)inb((uint16_t)(pm_timer_block + 2)) << 16;
    return v & 0x00FFFFFFu;
}

uint64_t acpi_pm_timer_us(void) {
    if (!pm_timer_block) return 0;
    return ((uint64_t)acpi_pm_timer() * 1000000ULL) / ACPI_PM_TMR_HZ;
}

void acpi_poweroff(void) {
    __asm__ __volatile__("cli");
    kprintf("ACPI: entering S5 (SLP_TYP=%u, PM1a_CNT=0x%x).\n",
            (unsigned int)s5_slp_typ, (unsigned int)pm1a_control_block);

    if (pm1a_control_block) {
        uint16_t value = inw(pm1a_control_block);
        value = (uint16_t)((value & ~(7u << 10)) | ((s5_slp_typ & 7u) << 10));
        value |= (uint16_t)(1u << 13);
        outw(pm1a_control_block, value);
        if (pm1b_control_block) outw(pm1b_control_block, value);
    } else {
        outw(0x0604, 0x3400);
        outw(0x0604, 0x2000);
        outw(0xB004, 0x3400);
        outw(0x4004, 0x3400);
    }

    for (;;) __asm__ __volatile__("cli; hlt");
}

void acpi_reboot(void) {
    __asm__ __volatile__("cli");
    kprintf("ACPI: reset via %s.\n",
            reset_address ? "FADT reset register" : "legacy port");

    if (reset_address && reset_value) {
        if (reset_space == 0) {
            volatile uint8_t* p = (volatile uint8_t*)(uintptr_t)reset_address;
            *p = reset_value;
        } else if (reset_space == 1) {
            outb((uint16_t)reset_address, reset_value);
        }
    }

    for (uint32_t i = 0; i < 100000; i++) io_wait();
    outb(0xCF9, 0x06);
    for (uint32_t i = 0; i < 100000; i++) io_wait();
    outb(0x64, 0xFE);

    for (;;) __asm__ __volatile__("cli; hlt");
}

void acpi_print_info(void) {
    if (!acpi_available) {
        kprintf("ACPI: not available\n");
        return;
    }

    kprintf("ACPI: RSDP @0x%llx rev=%u tables=%u\n",
            (unsigned long long)rsdp_address,
            (unsigned int)rsdp_revision,
            (unsigned int)acpi_table_total);
    kprintf("ACPI: tables:");
    for (uint32_t i = 0; i < acpi_table_total; i++) {
        kprintf(" %s", acpi_table_signature(i));
    }
    kprintf("\n");

    kprintf("ACPI: PM1a_EVT=0x%x PM1a_CNT=0x%x PM_TMR=0x%x width=%u SCI=%u S5=%u\n",
            (unsigned int)pm1a_event_block,
            (unsigned int)pm1a_control_block,
            (unsigned int)pm_timer_block,
            (unsigned int)pm_timer_length,
            (unsigned int)sci_interrupt,
            (unsigned int)s5_slp_typ);
    kprintf("ACPI: CPUs=%u LAPIC=0x%llx IOAPIC=0x%llx id=%u gsi=%u\n",
            (unsigned int)cpu_count,
            (unsigned long long)lapic_address,
            (unsigned long long)ioapic_address,
            (unsigned int)ioapic_id,
            (unsigned int)ioapic_gsi_base);
    if (pm_timer_block) {
        kprintf("ACPI: PM timer counter=0x%x (%u Hz, wraps at 24 bits)\n",
                (unsigned int)acpi_pm_timer(), (unsigned int)ACPI_PM_TMR_HZ);
    }
}
