/* vm_core.cpp - SODA-VM core: flat long-mode interpreter and paravirt console */
#include "vm.h"
#include "soda-pv.h"
#include <vector>
#include <deque>
#include <string>
#include <cstring>

struct soda_vm {
    std::vector<uint8_t> mem;
    uint64_t r[16];
    uint8_t xmm[16][16];
    uint64_t rip;
    uint64_t flags;
    bool halted;
    bool waiting;
    bool ctrl_off;
    std::string output;
    size_t output_pos;
    std::deque<uint8_t> input;
    std::string error;
    uint64_t cycles;

    uint64_t cr[5];
    bool paging;

    std::vector<uint8_t> disk;
    uint8_t ata_regs[8];
    int ata_phase;
    uint16_t ata_buf[256];
    int ata_pos;
    uint8_t ata_status;
    uint8_t ata_error;
    uint64_t ata_lba;
    uint32_t ata_count;

    uint8_t rtc_index;
};

static uint64_t mask_for(int size) {
    if (size == 1) return 0xFFULL;
    if (size == 2) return 0xFFFFULL;
    if (size == 4) return 0xFFFFFFFFULL;
    return ~0ULL;
}

static uint64_t sign_extend(uint64_t v, int size) {
    if (size == 8) return v;
    uint64_t m = 1ULL << (size * 8 - 1);
    return (v ^ m) - m;
}

static bool parity(uint64_t v) {
    v &= 0xFF;
    v ^= v >> 4; v ^= v >> 2; v ^= v >> 1;
    return !(v & 1);
}

static uint64_t pt_read64(soda_vm_t* vm, uint64_t addr) {
    if (addr + 8 > vm->mem.size()) return 0;
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)vm->mem[(size_t)addr + i] << (i * 8);
    return v;
}

static void pt_write64(soda_vm_t* vm, uint64_t addr, uint64_t v) {
    if (addr + 8 > vm->mem.size()) return;
    for (int i = 0; i < 8; i++) vm->mem[(size_t)addr + i] = (uint8_t)(v >> (i * 8));
}

static uint64_t page_translate(soda_vm_t* vm, uint64_t vaddr) {
    if (!vm->paging) return vaddr;
    uint64_t table = vm->cr[3] & 0x000FFFFFFFFFF000ULL;
    for (int level = 4; level >= 1; level--) {
        uint64_t idx = (vaddr >> (12 + 9 * (level - 1))) & 0x1FF;
        uint64_t e = pt_read64(vm, table + idx * 8);
        if (!(e & 1)) {
            vm->error = "page fault";
            vm->halted = true;
            return 0;
        }
        if (level == 3 && (e & 0x80))
            return (e & 0x000FFFFFC0000000ULL) + (vaddr & 0x3FFFFFFFULL);
        if (level == 2 && (e & 0x80))
            return (e & 0x000FFFFFFFE00000ULL) + (vaddr & 0x1FFFFFULL);
        if (level == 1)
            return (e & 0x000FFFFFFFFFF000ULL) + (vaddr & 0xFFFULL);
        table = e & 0x000FFFFFFFFFF000ULL;
    }
    return vaddr;
}

static uint16_t ata_identify_word(soda_vm_t* vm, int i) {
    if (i == 0) return 0x0040;
    if (i >= 27 && i < 47) {
        const char* model = "SODA-VM VIRTUAL DISK";
        char pair[2] = {0, 0};
        int p = (i - 27) * 2;
        pair[0] = (p < 20 && model[p]) ? model[p] : ' ';
        pair[1] = (p + 1 < 20 && model[p + 1]) ? model[p + 1] : ' ';
        return (uint16_t)((uint8_t)pair[0] << 8 | (uint8_t)pair[1]);
    }
    if (i == 60 || i == 61) {
        uint32_t sectors = (uint32_t)(vm->disk.size() / 512);
        return (uint16_t)(i == 60 ? (sectors & 0xFFFF) : (sectors >> 16));
    }
    return 0;
}

static void ata_command(soda_vm_t* vm, uint8_t cmd) {
    if (!vm->disk.size()) { vm->ata_status = 0x00; return; }
    uint32_t lba = (uint32_t)vm->ata_regs[3] |
                   ((uint32_t)vm->ata_regs[4] << 8) |
                   ((uint32_t)vm->ata_regs[5] << 16);
    vm->ata_lba = lba;
    vm->ata_count = vm->ata_regs[2] ? vm->ata_regs[2] : 1;
    if (cmd == 0xEC) {
        for (int i = 0; i < 256; i++) vm->ata_buf[i] = ata_identify_word(vm, i);
        vm->ata_phase = 1;
        vm->ata_pos = 0;
        vm->ata_status = 0x48;
        return;
    }
    if (cmd == 0x20) {
        if (lba >= vm->disk.size() / 512) { vm->ata_status = 0x41; vm->ata_error = 1; return; }
        const uint8_t* p = vm->disk.data() + (size_t)lba * 512;
        for (int i = 0; i < 256; i++)
            vm->ata_buf[i] = (uint16_t)p[i * 2] | ((uint16_t)p[i * 2 + 1] << 8);
        vm->ata_phase = 2;
        vm->ata_pos = 0;
        vm->ata_status = 0x48;
        return;
    }
    if (cmd == 0x30) {
        vm->ata_phase = 3;
        vm->ata_pos = 0;
        vm->ata_status = 0x48;
        return;
    }
    vm->ata_phase = 0;
    vm->ata_status = 0x40;
}

static uint64_t port_in(soda_vm_t* vm, int port, int size) {
    (void)size;
    if (port >= 0x3F8 && port <= 0x3FF) {
        if (port == 0x3F8) {
            if (vm->input.empty()) return 0;
            uint8_t c = vm->input.front();
            vm->input.pop_front();
            return c;
        }
        if (port == 0x3FD) return 0x20 | (vm->input.empty() ? 0 : 1) | 0x40;
        if (port == 0x3FA) return 0x01;
        return 0;
    }
    if (port == 0x1F0) {
        if (vm->ata_phase == 1 || vm->ata_phase == 2) {
            if (vm->ata_pos >= 256) { vm->ata_status = 0x40; vm->ata_phase = 0; return 0; }
            return vm->ata_buf[vm->ata_pos++];
        }
        return 0;
    }
    if (port == 0x1F7 || port == 0x3F6) return vm->ata_status;
    if (port == 0x1F1) return vm->ata_error;
    if (port == 0x71) {
        switch (vm->rtc_index & 0x3F) {
            case 0x04: return 0x12;
            case 0x07: return 0x01;
            case 0x08: return 0x12;
            case 0x09: return 0x26;
            case 0x0B: return 0x02;
            case 0x32: return 0x20;
            default: return 0;
        }
    }
    return 0;
}

static void port_out(soda_vm_t* vm, int port, int size, uint64_t v) {
    (void)size;
    uint8_t b = (uint8_t)v;
    if (port == 0x3F8) { vm->output.push_back((char)b); return; }
    if (port >= 0x3F8 && port <= 0x3FF) return;
    if (port == 0xE9) { vm->output.push_back((char)b); return; }
    if (port >= 0x1F0 && port <= 0x1F7) {
        int idx = port - 0x1F0;
        if (idx == 0) {
            if (vm->ata_phase == 3 && vm->ata_pos < 256) {
                vm->ata_buf[vm->ata_pos++] = (uint16_t)v;
                if (vm->ata_pos == 256) {
                    uint32_t sectors = (uint32_t)(vm->disk.size() / 512);
                    if (vm->ata_lba < sectors)
                        memcpy(vm->disk.data() + (size_t)vm->ata_lba * 512,
                               vm->ata_buf, 512);
                    vm->ata_phase = 0;
                    vm->ata_status = 0x40;
                }
            }
            return;
        }
        if (idx == 7) { ata_command(vm, b); return; }
        vm->ata_regs[idx] = b;
        return;
    }
    if (port == 0x70) { vm->rtc_index = b & 0x3F; return; }
    if (port == 0x3F6) { vm->ata_status = 0x40; return; }
}

static uint64_t phys_read(soda_vm_t* vm, uint64_t addr, int size) {
    if (addr >= SODA_PV_MMIO_BASE && addr < SODA_PV_MMIO_BASE + SODA_PV_MMIO_SIZE) {
        uint64_t off = addr - SODA_PV_MMIO_BASE;
        if (off == SODA_PV_REG_IN) {
            if (vm->input.empty()) return 0;
            uint8_t c = vm->input.front(); vm->input.pop_front(); return c;
        }
        if (off == SODA_PV_REG_STATUS) return vm->input.empty() ? 0 : 1;
        return 0;
    }
    uint64_t v = 0;
    for (int i = 0; i < size; i++) {
        uint64_t a = addr + i;
        if (a >= vm->mem.size()) { vm->error = "memory read out of range"; vm->halted = true; return 0; }
        v |= (uint64_t)vm->mem[(size_t)a] << (i * 8);
    }
    return v;
}

static void phys_write(soda_vm_t* vm, uint64_t addr, int size, uint64_t v) {
    if (addr >= SODA_PV_MMIO_BASE && addr < SODA_PV_MMIO_BASE + SODA_PV_MMIO_SIZE) {
        uint64_t off = addr - SODA_PV_MMIO_BASE;
        if (off == SODA_PV_REG_OUT) vm->output.push_back((char)(v & 0xFF));
        else if (off == SODA_PV_REG_CTRL && (v & 1)) { vm->halted = true; vm->ctrl_off = true; }
        return;
    }
    for (int i = 0; i < size; i++) {
        uint64_t a = addr + i;
        if (a >= vm->mem.size()) { vm->error = "memory write out of range"; vm->halted = true; return; }
        vm->mem[(size_t)a] = (uint8_t)(v >> (i * 8));
    }
}

static uint64_t rd(soda_vm_t* vm, uint64_t addr, int size) {
    uint64_t pa = page_translate(vm, addr);
    if (vm->halted) return 0;
    return phys_read(vm, pa, size);
}

static void wr(soda_vm_t* vm, uint64_t addr, int size, uint64_t v) {
    uint64_t pa = page_translate(vm, addr);
    if (vm->halted) return;
    phys_write(vm, pa, size, v);
}

static void build_identity_tables(soda_vm_t* vm) {
    uint64_t pml4 = 0x100000;
    uint64_t pdpt = 0x101000;
    for (uint64_t i = 0; i < 0x6000; i++) vm->mem[(size_t)(pml4 + i)] = 0;
    pt_write64(vm, pml4, pdpt | 0x3);
    for (int i = 0; i < 4; i++) {
        uint64_t pd = 0x102000 + (uint64_t)i * 0x1000;
        pt_write64(vm, pdpt + (uint64_t)i * 8, pd | 0x3);
        for (int j = 0; j < 512; j++) {
            uint64_t pa = (uint64_t)i * 0x40000000ULL + (uint64_t)j * 0x200000ULL;
            pt_write64(vm, pd + (uint64_t)j * 8, pa | 0x83);
        }
    }
    vm->cr[3] = pml4;
    vm->cr[0] = 0x80000001ULL;
    vm->paging = true;
}

static void vm_put32(soda_vm_t* vm, uint64_t at, uint32_t v) {
    for (int i = 0; i < 4; i++) vm->mem[(size_t)at + i] = (uint8_t)(v >> (i * 8));
}
static void vm_put64(soda_vm_t* vm, uint64_t at, uint64_t v) {
    for (int i = 0; i < 8; i++) vm->mem[(size_t)at + i] = (uint8_t)(v >> (i * 8));
}

static void build_bootinfo(soda_vm_t* vm) {
    uint64_t at = 0x9000;
    for (int i = 0; i < 0x1000; i++) vm->mem[(size_t)(at + i)] = 0;
    vm_put32(vm, at + 0, 0x41444F53u);
    vm_put32(vm, at + 4, 2u);
    vm_put32(vm, at + 8, 2u);
    vm_put32(vm, at + 12, 0u);
    uint64_t e = at + 16;
    vm_put64(vm, e + 0, 0x100000ULL);
    vm_put64(vm, e + 8, 0x0F00000ULL);
    vm_put32(vm, e + 16, 1u);
    vm_put32(vm, e + 20, 0u);
    e += 24;
    vm_put64(vm, e + 0, 0x0ULL);
    vm_put64(vm, e + 8, 0x100000ULL);
    vm_put32(vm, e + 16, 2u);
    vm_put32(vm, e + 20, 0u);
}

static uint8_t fetch8(soda_vm_t* vm) {
    uint8_t b = (uint8_t)rd(vm, vm->rip, 1);
    vm->rip++;
    return b;
}

static uint64_t fetch_imm(soda_vm_t* vm, int size) {
    uint64_t v = 0;
    for (int i = 0; i < size; i++) v |= (uint64_t)fetch8(vm) << (i * 8);
    return v;
}

static uint64_t get_reg(soda_vm_t* vm, int idx, int size, bool rex) {
    if (size == 1) {
        if (idx < 4) return vm->r[idx] & 0xFF;
        if (idx < 8 && !rex) return (vm->r[idx - 4] >> 8) & 0xFF;
        if (idx < 8) return vm->r[idx] & 0xFF;
        return vm->r[idx] & 0xFF;
    }
    return vm->r[idx] & mask_for(size);
}

static void set_reg(soda_vm_t* vm, int idx, int size, uint64_t v, bool rex) {
    if (size == 1) {
        if (idx < 4) vm->r[idx] = (vm->r[idx] & ~0xFFULL) | (v & 0xFF);
        else if (idx < 8 && !rex) vm->r[idx - 4] = (vm->r[idx - 4] & ~0xFF00ULL) | ((v & 0xFF) << 8);
        else vm->r[idx] = (vm->r[idx] & ~0xFFULL) | (v & 0xFF);
        return;
    }
    if (size == 4) { vm->r[idx] = v & 0xFFFFFFFFULL; return; }
    uint64_t m = mask_for(size);
    vm->r[idx] = (vm->r[idx] & ~m) | (v & m);
}

struct ModRM {
    int mod, reg, rm;
    bool is_mem;
    bool rip_rel;
    uint64_t addr;
    int size;
};

static ModRM decode_modrm(soda_vm_t* vm, int rex, int size) {
    ModRM m;
    uint8_t b = fetch8(vm);
    m.mod = b >> 6;
    m.reg = ((b >> 3) & 7) | ((rex & 4) ? 8 : 0);
    m.rm = (b & 7) | ((rex & 1) ? 8 : 0);
    m.is_mem = m.mod != 3;
    m.addr = 0;
    m.rip_rel = false;
    m.size = size;
    if (!m.is_mem) return m;
    int rm_low = b & 7;
    uint64_t base = 0, index = 0;
    int scale = 0;
    bool rip_rel = false;
    if (rm_low == 4) {
        uint8_t sib = fetch8(vm);
        scale = sib >> 6;
        int idx = ((sib >> 3) & 7) | ((rex & 2) ? 8 : 0);
        int base_low = sib & 7;
        if (idx != 4) index = vm->r[idx];
        if (base_low == 5 && m.mod == 0) {
            base = sign_extend(fetch_imm(vm, 4), 4);
            m.addr = base + (index << scale);
            return m;
        }
        base = vm->r[base_low | ((rex & 1) ? 8 : 0)];
    } else if (rm_low == 5 && m.mod == 0) {
        rip_rel = true;
    } else {
        base = vm->r[rm_low | ((rex & 1) ? 8 : 0)];
    }
    if (m.mod == 1) base += sign_extend(fetch_imm(vm, 1), 1);
    else if (m.mod == 2) base += sign_extend(fetch_imm(vm, 4), 4);
    if (rip_rel && m.mod == 0) {
        uint64_t disp = sign_extend(fetch_imm(vm, 4), 4);
        base = vm->rip + disp;
        m.rip_rel = true;
    }
    m.addr = base + (index << scale);
    return m;
}

static uint64_t read_rm(soda_vm_t* vm, const ModRM& m, bool rex) {
    if (m.is_mem) return rd(vm, m.addr, m.size);
    return get_reg(vm, m.rm, m.size, rex);
}

static void write_rm(soda_vm_t* vm, const ModRM& m, bool rex, uint64_t v) {
    if (m.is_mem) wr(vm, m.addr, m.size, v);
    else set_reg(vm, m.rm, m.size, v, rex);
}

static void rip_adjust(ModRM& m, int bytes) {
    if (m.rip_rel) m.addr += (uint64_t)bytes;
}

static void xmm_load(soda_vm_t* vm, int idx, uint64_t addr) {
    for (int i = 0; i < 16; i++) vm->xmm[idx][i] = (uint8_t)rd(vm, addr + i, 1);
}
static void xmm_store(soda_vm_t* vm, int idx, uint64_t addr) {
    for (int i = 0; i < 16; i++) wr(vm, addr + i, 1, vm->xmm[idx][i]);
}
static void xmm_copy(soda_vm_t* vm, int dst, int src) {
    memcpy(vm->xmm[dst], vm->xmm[src], 16);
}

static void set_szp(soda_vm_t* vm, uint64_t res, int size) {
    uint64_t m = mask_for(size);
    res &= m;
    vm->flags &= ~((1ULL << 6) | (1ULL << 7) | (1ULL << 2));
    if (res == 0) vm->flags |= 1ULL << 6;
    if (res & (1ULL << (size * 8 - 1))) vm->flags |= 1ULL << 7;
    if (parity(res)) vm->flags |= 1ULL << 2;
}

static void set_add(soda_vm_t* vm, uint64_t a, uint64_t b, uint64_t res, int size) {
    uint64_t m = mask_for(size);
    vm->flags &= ~((1ULL << 0) | (1ULL << 11));
    if ((res & m) < (a & m)) vm->flags |= 1ULL << 0;
    if ((~(a ^ b) & (a ^ res)) & (1ULL << (size * 8 - 1))) vm->flags |= 1ULL << 11;
    set_szp(vm, res, size);
}

static void set_sub(soda_vm_t* vm, uint64_t a, uint64_t b, uint64_t res, int size) {
    uint64_t m = mask_for(size);
    vm->flags &= ~((1ULL << 0) | (1ULL << 11));
    if ((a & m) < (b & m)) vm->flags |= 1ULL << 0;
    if (((a ^ b) & (a ^ res)) & (1ULL << (size * 8 - 1))) vm->flags |= 1ULL << 11;
    set_szp(vm, res, size);
}

static bool cond(soda_vm_t* vm, int cc) {
    bool cf = (vm->flags >> 0) & 1, zf = (vm->flags >> 6) & 1;
    bool sf = (vm->flags >> 7) & 1, of = (vm->flags >> 11) & 1;
    switch (cc & 0xF) {
        case 0: return of; case 1: return !of;
        case 2: return cf; case 3: return !cf;
        case 4: return zf; case 5: return !zf;
        case 6: return cf || zf; case 7: return !cf && !zf;
        case 8: return sf; case 9: return !sf;
        case 10: return sf != of; case 11: return sf == of;
        case 12: return zf || sf != of; case 13: return !zf && sf == of;
        case 14: return zf || sf != of; case 15: return !zf && sf == of;
    }
    return false;
}

static int alu(soda_vm_t* vm, int op, uint64_t a, uint64_t b, int size) {
    uint64_t res = 0;
    switch (op) {
        case 0: res = a + b; set_add(vm, a, b, res, size); break;
        case 1: res = a | b; vm->flags &= ~(1ULL << 0); set_szp(vm, res, size); break;
        case 2: res = a + b + ((vm->flags >> 0) & 1); set_add(vm, a, b, res, size); break;
        case 3: res = a - b - ((vm->flags >> 0) & 1); set_sub(vm, a, b, res, size); break;
        case 4: res = a & b; vm->flags &= ~(1ULL << 0); set_szp(vm, res, size); break;
        case 5: res = a - b; set_sub(vm, a, b, res, size); break;
        case 6: res = a ^ b; vm->flags &= ~(1ULL << 0); set_szp(vm, res, size); break;
        case 7: res = a - b; set_sub(vm, a, b, res, size); break;
        default: res = 0;
    }
    return 0;
}

static void push(soda_vm_t* vm, uint64_t v) {
    vm->r[4] -= 8;
    wr(vm, vm->r[4], 8, v);
}
static uint64_t pop(soda_vm_t* vm) {
    uint64_t v = rd(vm, vm->r[4], 8);
    vm->r[4] += 8;
    return v;
}

static void step(soda_vm_t* vm) {
    if (vm->halted) return;
    vm->cycles++;
    bool p66 = false, p67 = false, pf2 = false, pf3 = false;
    int rex = 0;
    for (;;) {
        uint8_t p = (uint8_t)rd(vm, vm->rip, 1);
        if (p == 0x66) { p66 = true; vm->rip++; continue; }
        if (p == 0x67) { p67 = true; vm->rip++; continue; }
        if (p == 0xF2) { pf2 = true; vm->rip++; continue; }
        if (p == 0xF3) { pf3 = true; vm->rip++; continue; }
        if (p == 0x2E || p == 0x36 || p == 0x3E || p == 0x26 || p == 0x64 || p == 0x65 || p == 0xF0) { vm->rip++; continue; }
        if ((p & 0xF0) == 0x40) { rex = p; vm->rip++; continue; }
        break;
    }
    (void)p67; (void)pf2;
    bool rep = pf3;
    int opsize = (rex & 8) ? 8 : (p66 ? 2 : 4);
    uint8_t op = fetch8(vm);

    if (op == 0x90) return;
    if (op == 0xF4) { vm->waiting = true; return; }
    if (op == 0xFA || op == 0xFB) return;
    if (op == 0xFC) { vm->flags &= ~(1ULL << 10); return; }
    if (op == 0xFD) { vm->flags |= 1ULL << 10; return; }
    if (op == 0xCC) { vm->halted = true; return; }
    if (op == 0x0F) {
        uint8_t op2 = fetch8(vm);
        if (op2 == 0x20 || op2 == 0x22) {
            ModRM m = decode_modrm(vm, rex, 8);
            int cr = m.reg & 7;
            if (op2 == 0x22) {
                uint64_t v = get_reg(vm, m.rm, 8, rex);
                if (cr < 5) vm->cr[cr] = v;
                if (cr == 0) vm->paging = (v & 0x80000000ULL) != 0;
            } else {
                set_reg(vm, m.rm, 8, cr < 5 ? vm->cr[cr] : 0, rex);
            }
            return;
        }
        if (op2 == 0x01) {
            (void)decode_modrm(vm, rex, opsize);
            return;
        }
        if (op2 == 0xAE) { (void)decode_modrm(vm, rex, opsize); return; }
        if (op2 == 0x09 || op2 == 0x30 || op2 == 0x32) return;
        if (op2 == 0x0B) { vm->halted = true; return; }
        if (op2 >= 0x90 && op2 <= 0x9F) {
            ModRM m = decode_modrm(vm, rex, 1);
            write_rm(vm, m, rex, cond(vm, op2 & 0xF) ? 1 : 0);
            return;
        }
        if (op2 == 0xBC || op2 == 0xBD) {
            ModRM m = decode_modrm(vm, rex, opsize);
            uint64_t v = read_rm(vm, m, rex);
            int n = -1;
            for (int i = 0; i < 64; i++) if ((v >> i) & 1) { n = i; break; }
            if (n < 0) vm->flags |= 1ULL << 6;
            else { vm->flags &= ~(1ULL << 6); if (op2 == 0xBD) n = 63 - n; }
            set_reg(vm, m.reg, opsize, (uint64_t)n, rex);
            return;
        }
        if (op2 == 0xB0 || op2 == 0xB1) {
            ModRM m = decode_modrm(vm, rex, opsize);
            uint64_t a = get_reg(vm, 0, opsize, rex);
            uint64_t b = read_rm(vm, m, rex);
            set_sub(vm, a, b, a - b, opsize);
            if (a == b) write_rm(vm, m, rex, get_reg(vm, m.reg, opsize, rex));
            else set_reg(vm, 0, opsize, b, rex);
            return;
        }
        if (op2 == 0xC0 || op2 == 0xC1) {
            ModRM m = decode_modrm(vm, rex, opsize);
            uint64_t a = get_reg(vm, 0, opsize, rex);
            uint64_t b = read_rm(vm, m, rex);
            write_rm(vm, m, rex, a);
            set_reg(vm, 0, opsize, b, rex);
            return;
        }
        if (op2 >= 0xC8 && op2 <= 0xCF) {
            int rr = op2 - 0xC8;
            uint64_t v = vm->r[rr];
            vm->r[rr] = ((v & 0xFFULL) << 56) | ((v & 0xFF00ULL) << 40) |
                        ((v & 0xFF0000ULL) << 24) | ((v & 0xFF000000ULL) << 8) |
                        ((v >> 8) & 0xFF000000ULL) | ((v >> 24) & 0xFF0000ULL) |
                        ((v >> 40) & 0xFF00ULL) | ((v >> 56) & 0xFFULL);
            return;
        }
        if (op2 == 0xA3 || op2 == 0xAB || op2 == 0xB3 || op2 == 0xBB) {
            ModRM m = decode_modrm(vm, rex, opsize);
            uint64_t bit = get_reg(vm, m.reg, opsize, rex) & 63;
            uint64_t v = read_rm(vm, m, rex);
            vm->flags = (vm->flags & ~1ULL) | ((v >> bit) & 1);
            if (op2 == 0xAB) v |= 1ULL << bit;
            else if (op2 == 0xB3) v &= ~(1ULL << bit);
            else if (op2 == 0xBB) v ^= 1ULL << bit;
            write_rm(vm, m, rex, v);
            return;
        }
        if (op2 >= 0x80 && op2 <= 0x8F) {
            uint64_t rel = sign_extend(fetch_imm(vm, 4), 4);
            if (cond(vm, op2 & 0xF)) vm->rip += rel;
            return;
        }
        if (op2 == 0x6F || op2 == 0x7F || op2 == 0x28 || op2 == 0x29 ||
            op2 == 0x10 || op2 == 0x11) {
            ModRM m = decode_modrm(vm, rex, 16);
            if (op2 == 0x6F || op2 == 0x28 || op2 == 0x10) {
                if (m.is_mem) xmm_load(vm, m.reg, m.addr);
                else xmm_copy(vm, m.reg, m.rm);
            } else {
                if (m.is_mem) xmm_store(vm, m.reg, m.addr);
                else xmm_copy(vm, m.rm, m.reg);
            }
            return;
        }
        if (op2 == 0x6E || op2 == 0x7E) {
            ModRM m = decode_modrm(vm, rex, 4);
            if (op2 == 0x6E) {
                uint64_t v = read_rm(vm, m, rex);
                memset(vm->xmm[m.reg], 0, 16);
                for (int i = 0; i < 4; i++) vm->xmm[m.reg][i] = (uint8_t)(v >> (i * 8));
            } else {
                uint64_t v = 0;
                for (int i = 0; i < 4; i++) v |= (uint64_t)vm->xmm[m.reg][i] << (i * 8);
                write_rm(vm, m, rex, v);
            }
            return;
        }
        if (op2 == 0xEF || op2 == 0x57) {
            ModRM m = decode_modrm(vm, rex, 16);
            uint8_t tmp[16];
            if (m.is_mem) { for (int i = 0; i < 16; i++) tmp[i] = (uint8_t)rd(vm, m.addr + i, 1); }
            else memcpy(tmp, vm->xmm[m.rm], 16);
            for (int i = 0; i < 16; i++) vm->xmm[m.reg][i] ^= tmp[i];
            return;
        }
        if (op2 == 0x1F) { (void)decode_modrm(vm, rex, opsize); return; }
        if (op2 == 0xA2) {
            uint32_t leaf = (uint32_t)vm->r[0];
            if (leaf == SODA_PV_CPUID_LEAF) {
                vm->r[0] = SODA_PV_VERSION;
                vm->r[1] = SODA_PV_SIGNATURE_EBX;
                vm->r[2] = SODA_PV_SIGNATURE_ECX;
                vm->r[3] = SODA_PV_SIGNATURE_EDX;
            } else if (leaf == 0) {
                vm->r[0] = 1; vm->r[1] = 0x756E6547; vm->r[2] = 0x49656E69; vm->r[3] = 0x6C65746E;
            } else if (leaf == 0x80000000) {
                vm->r[0] = 0x80000001;
            } else if (leaf == 0x80000001) {
                vm->r[0] = 0; vm->r[1] = 0; vm->r[2] = 0; vm->r[3] = 0;
            } else {
                vm->r[0] = 0; vm->r[1] = 0; vm->r[2] = 0; vm->r[3] = 0;
            }
            return;
        }
        if (op2 == 0xAF) {
            ModRM m = decode_modrm(vm, rex, opsize);
            int64_t a = (int64_t)sign_extend(vm->r[m.reg] & mask_for(opsize), opsize);
            int64_t b = (int64_t)sign_extend(read_rm(vm, m, rex), opsize);
            set_reg(vm, m.reg, opsize, (uint64_t)(a * b), rex);
            vm->flags &= ~((1ULL << 0) | (1ULL << 11));
            return;
        }
        if (op2 == 0xB6 || op2 == 0xB7 || op2 == 0xBE || op2 == 0xBF) {
            int ssz = (op2 == 0xB6 || op2 == 0xBE) ? 1 : 2;
            ModRM m = decode_modrm(vm, rex, ssz);
            uint64_t v = read_rm(vm, m, rex);
            if (op2 == 0xBE || op2 == 0xBF) v = sign_extend(v, ssz);
            set_reg(vm, m.reg, opsize, v, rex);
            return;
        }
        if (op2 == 0x05) { vm->halted = true; return; }
        if (op2 == 0x31) { vm->r[0] = vm->cycles; vm->r[3] = 0; return; }
        if (op2 >= 0x40 && op2 <= 0x4F) {
            ModRM m = decode_modrm(vm, rex, opsize);
            if (cond(vm, op2 & 0xF)) set_reg(vm, m.reg, opsize, read_rm(vm, m, rex), rex);
            return;
        }
        if (op2 == 0x01 || op2 == 0x09 || op2 == 0x11 || op2 == 0x19 || op2 == 0x21 || op2 == 0x29 || op2 == 0x31 || op2 == 0x39) {
            ModRM m = decode_modrm(vm, rex, opsize);
            int aop = (op2 >> 3) & 7;
            uint64_t a = read_rm(vm, m, rex);
            uint64_t b = vm->r[m.reg] & mask_for(opsize);
            alu(vm, aop, a, b, opsize);
            return;
        }
        vm->error = "unsupported 0F opcode";
        vm->halted = true;
        return;
    }

    if (op >= 0x50 && op <= 0x57) { push(vm, vm->r[(op - 0x50) | ((rex & 1) ? 8 : 0)]); return; }
    if (op >= 0x58 && op <= 0x5F) { vm->r[(op - 0x58) | ((rex & 1) ? 8 : 0)] = pop(vm); return; }
    if (op >= 0x70 && op <= 0x7F) {
        uint64_t rel = sign_extend(fetch_imm(vm, 1), 1);
        if (cond(vm, op & 0xF)) vm->rip += rel;
        return;
    }
    if (op >= 0xB0 && op <= 0xB7) {
        set_reg(vm, (op - 0xB0) | ((rex & 1) ? 8 : 0), 1, fetch_imm(vm, 1), rex);
        return;
    }
    if (op >= 0xB8 && op <= 0xBF) {
        int sz = (rex & 8) ? 8 : opsize;
        uint64_t v = fetch_imm(vm, sz);
        set_reg(vm, (op - 0xB8) | ((rex & 1) ? 8 : 0), sz, v, rex);
        return;
    }
    if (op >= 0x40 && op <= 0x4F) return;
    if (op == 0xE8) { uint64_t rel = sign_extend(fetch_imm(vm, 4), 4); push(vm, vm->rip); vm->rip += rel; return; }
    if (op == 0xE9) { uint64_t rel = sign_extend(fetch_imm(vm, 4), 4); vm->rip += rel; return; }
    if (op == 0xEB) { uint64_t rel = sign_extend(fetch_imm(vm, 1), 1); vm->rip += rel; return; }
    if (op == 0xC3) { vm->rip = pop(vm); return; }
    if (op == 0xC2) { uint64_t n = fetch_imm(vm, 2); vm->rip = pop(vm); vm->r[4] += n; return; }
    if (op == 0xE0 || op == 0xE1 || op == 0xE2) {
        uint64_t rel = sign_extend(fetch_imm(vm, 1), 1);
        vm->r[1]--;
        bool take = (op == 0xE0) ? (vm->r[1] && !((vm->flags >> 6) & 1)) :
                    (op == 0xE1) ? (vm->r[1] && ((vm->flags >> 6) & 1)) : (vm->r[1] != 0);
        if (take) vm->rip += rel;
        return;
    }
    if (op == 0xA4 || op == 0xA5 || op == 0xAA || op == 0xAB ||
        op == 0xAC || op == 0xAD || op == 0xA6 || op == 0xA7 ||
        op == 0xAE || op == 0xAF) {
        int sz = (op & 1) ? opsize : 1;
        uint64_t count = rep ? vm->r[1] : 1;
        int step = (vm->flags & (1ULL << 10)) ? -sz : sz;
        while (count--) {
            if (op == 0xA4 || op == 0xA5) wr(vm, vm->r[7], sz, rd(vm, vm->r[6], sz));
            else if (op == 0xAA || op == 0xAB) wr(vm, vm->r[7], sz, get_reg(vm, 0, sz, rex));
            else if (op == 0xAC || op == 0xAD) set_reg(vm, 0, sz, rd(vm, vm->r[6], sz), rex);
            else if (op == 0xA6 || op == 0xA7) {
                uint64_t a = rd(vm, vm->r[6], sz), b = rd(vm, vm->r[7], sz);
                set_sub(vm, a, b, a - b, sz);
            } else {
                uint64_t a = get_reg(vm, 0, sz, rex), b = rd(vm, vm->r[7], sz);
                set_sub(vm, a, b, a - b, sz);
            }
            if (op == 0xA4 || op == 0xA5 || op == 0xAC || op == 0xAD || op == 0xA6 || op == 0xA7) vm->r[6] += step;
            if (op != 0xAC && op != 0xAD && op != 0xA6 && op != 0xA7) vm->r[7] += step;
            if (rep && vm->r[1]) vm->r[1]--;
            if (vm->halted) break;
        }
        return;
    }
    if (op == 0xF6) {
        ModRM m = decode_modrm(vm, rex, 1);
        uint64_t v = 0;
        if (m.reg == 0 || m.reg == 1) {
            uint64_t imm = fetch_imm(vm, 1);
            rip_adjust(m, 1);
            v = read_rm(vm, m, rex);
            set_szp(vm, v & imm, 1);
            vm->flags &= ~1ULL;
            return;
        }
        v = read_rm(vm, m, rex);
        if (m.reg == 2) write_rm(vm, m, rex, ~v);
        else if (m.reg == 3) { uint64_t r = (uint64_t)(-(int64_t)v); set_sub(vm, 0, v, r, 1); write_rm(vm, m, rex, r); }
        else if (m.reg == 4) { vm->r[0] = (vm->r[0] & ~0xFFFFULL) | ((vm->r[0] & 0xFF) * v); }
        else if (m.reg == 6 && v) { vm->r[0] = (vm->r[0] & 0xFF) / v; vm->r[2] = (vm->r[0] & 0xFF) % v; }
        return;
    }
    if (op == 0xFE) {
        ModRM m = decode_modrm(vm, rex, 1);
        uint64_t v = read_rm(vm, m, rex);
        if (m.reg == 0) v++; else if (m.reg == 1) v--; else return;
        write_rm(vm, m, rex, v);
        set_szp(vm, v, 1);
        return;
    }
    if (op == 0x8F) {
        ModRM m = decode_modrm(vm, rex, opsize);
        write_rm(vm, m, rex, pop(vm));
        return;
    }
    if (op == 0x87) {
        ModRM m = decode_modrm(vm, rex, opsize);
        uint64_t a = read_rm(vm, m, rex);
        uint64_t b = get_reg(vm, m.reg, opsize, rex);
        write_rm(vm, m, rex, b);
        set_reg(vm, m.reg, opsize, a, rex);
        return;
    }
    if (op == 0x9C) { push(vm, vm->flags); return; }
    if (op == 0x9D) { vm->flags = pop(vm); return; }
    if (op == 0xC9) { vm->r[4] = vm->r[5]; vm->r[5] = pop(vm); return; }
    if (op == 0xF7) {
        ModRM m = decode_modrm(vm, rex, opsize);
        uint64_t v = 0;
        if (m.reg == 0 || m.reg == 1) {
            int isz = (opsize == 8 ? 4 : opsize);
            uint64_t imm = fetch_imm(vm, isz);
            rip_adjust(m, isz);
            v = read_rm(vm, m, rex);
            vm->flags &= ~1ULL;
            set_szp(vm, v & imm, opsize);
            return;
        }
        v = read_rm(vm, m, rex);
        if (m.reg == 2) { write_rm(vm, m, rex, ~v); }
        else if (m.reg == 3) { set_sub(vm, 0, v, (uint64_t)(-(int64_t)v), opsize); write_rm(vm, m, rex, (uint64_t)(-(int64_t)v)); }
        else if (m.reg == 4) {
            uint64_t a = vm->r[0] & mask_for(opsize);
            unsigned __int128 p = (unsigned __int128)a * v;
            vm->r[0] = (uint64_t)p;
            vm->r[2] = (uint64_t)(p >> 64);
        }
        return;
    }
    if (op == 0xFF) {
        ModRM m = decode_modrm(vm, rex, opsize);
        if (m.reg == 0 || m.reg == 1) {
            uint64_t v = read_rm(vm, m, rex);
            if (m.reg == 0) v++;
            else v--;
            write_rm(vm, m, rex, v);
            set_szp(vm, v, opsize);
        } else if (m.reg == 2) {
            push(vm, vm->rip);
            vm->rip = read_rm(vm, m, rex);
        } else if (m.reg == 4) {
            vm->rip = read_rm(vm, m, rex);
        } else if (m.reg == 6) {
            push(vm, read_rm(vm, m, rex));
        }
        return;
    }
    if (op == 0x68) { push(vm, fetch_imm(vm, 4)); return; }
    if (op == 0x6A) { push(vm, sign_extend(fetch_imm(vm, 1), 1)); return; }
    if (op == 0x8D) {
        ModRM m = decode_modrm(vm, rex, opsize);
        set_reg(vm, m.reg, opsize, m.addr, rex);
        return;
    }
    if (op >= 0x88 && op <= 0x8B) {
        int sz = (op & 1) ? opsize : 1;
        ModRM m = decode_modrm(vm, rex, sz);
        if (op & 2) set_reg(vm, m.reg, sz, read_rm(vm, m, rex), rex);
        else write_rm(vm, m, rex, get_reg(vm, m.reg, sz, rex));
        return;
    }
    if (op == 0x84 || op == 0x85) {
        int sz = (op == 0x84) ? 1 : opsize;
        ModRM m = decode_modrm(vm, rex, sz);
        uint64_t v = read_rm(vm, m, rex) & get_reg(vm, m.reg, sz, rex);
        set_szp(vm, v, sz);

        vm->flags &= ~(1ULL << 0);
        return;
    }
    if (op == 0xC6 || op == 0xC7) {
        int sz = (op == 0xC6) ? 1 : opsize;
        ModRM m = decode_modrm(vm, rex, sz);
        int isz = (sz == 8 ? 4 : sz);
        uint64_t v = fetch_imm(vm, isz);
        rip_adjust(m, isz);
        write_rm(vm, m, rex, v);
        return;
    }
    if (op <= 0x3D) {
        int aop = (op >> 3) & 7;
        int form = op & 7;
        int sz = (form & 1) ? opsize : 1;
        if (form == 0 || form == 1) {
            ModRM m = decode_modrm(vm, rex, sz);
            uint64_t a = read_rm(vm, m, rex);
            uint64_t b = get_reg(vm, m.reg, sz, rex);
            alu(vm, aop, a, b, sz);
            if (aop != 7) write_rm(vm, m, rex, (uint64_t)(aop == 0 ? a + b : aop == 5 ? a - b :
                                                              aop == 4 ? a & b : aop == 6 ? a ^ b : a | b));
            return;
        }
        if (form == 2 || form == 3) {
            ModRM m = decode_modrm(vm, rex, sz);
            uint64_t a = get_reg(vm, m.reg, sz, rex);
            uint64_t b = read_rm(vm, m, rex);
            alu(vm, aop, a, b, sz);
            if (aop != 7) set_reg(vm, m.reg, sz, (uint64_t)(aop == 0 ? a + b : aop == 5 ? a - b :
                                                              aop == 4 ? a & b : aop == 6 ? a ^ b : a | b), rex);
            return;
        }
        if (form == 4 || form == 5) {
            uint64_t imm = fetch_imm(vm, sz == 8 ? 4 : sz);
            uint64_t a = get_reg(vm, 0, sz, rex);
            alu(vm, aop, a, imm, sz);
            if (aop != 7) set_reg(vm, 0, sz, (uint64_t)(aop == 0 ? a + imm : aop == 5 ? a - imm :
                                                        aop == 4 ? a & imm : aop == 6 ? a ^ imm : a | imm), rex);
            return;
        }
    }
    if (op == 0x80 || op == 0x81 || op == 0x83) {
        int sz = (op == 0x80) ? 1 : opsize;
        ModRM m = decode_modrm(vm, rex, sz);
        int isz = (op == 0x83) ? 1 : (sz == 8 ? 4 : sz);
        uint64_t imm = fetch_imm(vm, isz);
        if (op == 0x83) imm = sign_extend(imm, 1);
        rip_adjust(m, isz);
        uint64_t a = read_rm(vm, m, rex);
        alu(vm, m.reg, a, imm, sz);
        if (m.reg != 7) write_rm(vm, m, rex, (uint64_t)(m.reg == 0 ? a + imm : m.reg == 5 ? a - imm :
                                                         m.reg == 4 ? a & imm : m.reg == 6 ? a ^ imm : a | imm));
        return;
    }
    if (op == 0xA8 || op == 0xA9) {
        int sz = (op == 0xA8) ? 1 : opsize;
        uint64_t imm = fetch_imm(vm, sz == 8 ? 4 : sz);
        uint64_t a = get_reg(vm, 0, sz, rex);
        set_szp(vm, a & imm, sz);
        vm->flags &= ~1ULL;
        return;
    }
    if (op == 0xC0 || op == 0xC1 || op == 0xD0 || op == 0xD1 || op == 0xD2 || op == 0xD3) {
        int sz = (op == 0xC0 || op == 0xD0 || op == 0xD2) ? 1 : opsize;
        ModRM m = decode_modrm(vm, rex, sz);
        uint64_t cnt = (op <= 0xC1) ? fetch_imm(vm, 1) : (op == 0xD0 || op == 0xD1) ? 1 : (vm->r[1] & 0x3F);
        if (op <= 0xC1) rip_adjust(m, 1);
        uint64_t v = read_rm(vm, m, rex);
        uint64_t res = v;
        if (m.reg == 4 || m.reg == 0) res = v << cnt;
        else if (m.reg == 5 || m.reg == 1) res = v >> cnt;
        else if (m.reg == 7 || m.reg == 2 || m.reg == 3)
            res = (uint64_t)((int64_t)sign_extend(v, sz) >> cnt);
        write_rm(vm, m, rex, res);
        set_szp(vm, res, sz);
        return;
    }
    if (op == 0x69 || op == 0x6B) {
        ModRM m = decode_modrm(vm, rex, opsize);
        int isz = (op == 0x6B ? 1 : (opsize == 8 ? 4 : opsize));
        uint64_t imm = fetch_imm(vm, isz);
        if (op == 0x6B) imm = sign_extend(imm, 1);
        rip_adjust(m, isz);
        int64_t a = (int64_t)sign_extend(read_rm(vm, m, rex), opsize);
        set_reg(vm, m.reg, opsize, (uint64_t)(a * (int64_t)imm), rex);
        return;
    }
    if (op == 0x63) {
        ModRM m = decode_modrm(vm, rex, 4);
        set_reg(vm, m.reg, 8, sign_extend(read_rm(vm, m, rex), 4), rex);
        return;
    }
    if (op == 0x98) { if (rex & 8) vm->r[0] = sign_extend(vm->r[0], 4); else vm->r[0] = sign_extend(vm->r[0], 1); return; }
    if (op == 0x99) { if (rex & 8) vm->r[2] = ((int64_t)vm->r[0] < 0) ? ~0ULL : 0; else vm->r[2] = ((int32_t)vm->r[0] < 0) ? ~0ULL : 0; return; }
    if (op == 0xE4 || op == 0xE5 || op == 0xE6 || op == 0xE7 || op == 0xEC || op == 0xED || op == 0xEE || op == 0xEF) {
        int port;
        if (op == 0xE4 || op == 0xE5 || op == 0xE6 || op == 0xE7) port = (int)fetch_imm(vm, 1);
        else port = (int)(vm->r[2] & 0xFFFF);
        int sz = (op == 0xE4 || op == 0xE6 || op == 0xEC || op == 0xEE) ? 1 : (p66 ? 2 : 4);
        if (op == 0xE4 || op == 0xE5 || op == 0xEC || op == 0xED)
            set_reg(vm, 0, sz, port_in(vm, port, sz), rex);
        else
            port_out(vm, port, sz, vm->r[0] & mask_for(sz));
        return;
    }
    vm->error = "unsupported opcode";
    vm->halted = true;
}

extern "C" soda_vm_t* soda_vm_create(uint32_t memory_mb) {
    if (memory_mb < 4) memory_mb = 4;
    if (memory_mb > 256) memory_mb = 256;
    soda_vm_t* vm = new soda_vm_t();
    vm->mem.assign((size_t)memory_mb * 1024u * 1024u, 0);
    vm->r[4] = vm->mem.size() - 0x10000;
    vm->rip = 0x1000;
    vm->flags = 2;
    vm->halted = false;
    vm->waiting = false;
    vm->ctrl_off = false;
    vm->output_pos = 0;
    vm->cycles = 0;
    vm->paging = false;
    memset(vm->xmm, 0, sizeof(vm->xmm));
    memset(vm->cr, 0, sizeof(vm->cr));
    memset(vm->ata_regs, 0, sizeof(vm->ata_regs));
    vm->ata_phase = 0;
    vm->ata_pos = 0;
    vm->ata_status = 0x40;
    vm->ata_error = 0;
    vm->ata_lba = 0;
    vm->ata_count = 1;
    vm->rtc_index = 0;
    return vm;
}

extern "C" void soda_vm_destroy(soda_vm_t* vm) { delete vm; }

static uint16_t rd16(const uint8_t* p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t rd64(const uint8_t* p) { return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32); }

static int load_elf(soda_vm_t* vm, const uint8_t* p, size_t size) {
    if (size < 64) return -5;
    uint64_t entry = rd64(p + 24);
    uint64_t phoff = rd64(p + 32);
    uint16_t phentsize = rd16(p + 54);
    uint16_t phnum = rd16(p + 56);
    if (phoff + (uint64_t)phentsize * phnum > size) return -6;
    for (int i = 0; i < phnum; i++) {
        const uint8_t* ph = p + phoff + (size_t)i * phentsize;
        uint32_t type = rd32(ph + 0);
        if (type != 1) continue;
        uint64_t off = rd64(ph + 8);
        uint64_t vaddr = rd64(ph + 16);
        uint64_t paddr = rd64(ph + 24);
        uint64_t filesz = rd64(ph + 32);
        uint64_t memsz = rd64(ph + 40);
        uint64_t dest = paddr ? paddr : vaddr;
        if (off + filesz > size || dest + memsz > vm->mem.size()) return -7;
        if (filesz) memcpy(vm->mem.data() + dest, p + off, (size_t)filesz);
        if (memsz > filesz) memset(vm->mem.data() + dest + filesz, 0, (size_t)(memsz - filesz));
    }
    build_identity_tables(vm);
    build_bootinfo(vm);
    vm->rip = entry;
    vm->r[4] = 0x278000;
    vm->r[7] = 0x9000;
    vm->paging = true;
    vm->waiting = false;
    return 0;
}

extern "C" int soda_vm_load(soda_vm_t* vm, const void* image, size_t size) {
    if (!vm || !image || size < 4) return -1;
    const uint8_t* p = (const uint8_t*)image;
    if (size >= 64 && p[0] == 0x7F && p[1] == 'E' && p[2] == 'L' && p[3] == 'F') {
        return load_elf(vm, p, size);
    }
    if (size >= sizeof(soda_pv_image_t) && p[0] == 'S' && p[1] == 'V' && p[2] == 'M' && p[3] == '1') {
        soda_pv_image_t h;
        memcpy(&h, p, sizeof(h));
        if (h.version != 1 || h.image_size > size - sizeof(h)) return -2;
        if (h.load_addr + h.mem_size > vm->mem.size()) return -3;
        memset(vm->mem.data() + h.load_addr, 0, (size_t)h.mem_size);
        memcpy(vm->mem.data() + h.load_addr, p + sizeof(h), (size_t)h.image_size);
        vm->rip = h.entry;
        return 0;
    }
    if (size >= 512 && p[510] == 0x55 && p[511] == 0xAA) {
        vm->error = "BIOS floppy images are not supported; use out/soda-vm.img";
        return -4;
    }
    if (0x1000 + size > vm->mem.size()) return -3;
    memcpy(vm->mem.data() + 0x1000, p, size);
    vm->rip = 0x1000;
    return 0;
}

extern "C" int soda_vm_set_disk(soda_vm_t* vm, const void* image, size_t size) {
    if (!vm) return -1;
    vm->disk.assign((const uint8_t*)image, (const uint8_t*)image + size);
    return 0;
}

extern "C" int soda_vm_feed_line(soda_vm_t* vm, const char* line) {
    if (!vm || !line) return -1;
    for (const char* p = line; *p; p++) vm->input.push_back((uint8_t)*p);
    vm->input.push_back('\n');
    return 0;
}

extern "C" int soda_vm_run(soda_vm_t* vm, int max_cycles) {
    if (!vm) return -1;
    if (max_cycles <= 0) max_cycles = 1000000;
    vm->waiting = false;
    for (int i = 0; i < max_cycles && !vm->halted; i++) {
        step(vm);
        if (vm->waiting) break;
    }
    return vm->halted ? 0 : 1;
}

extern "C" int soda_vm_read_output(soda_vm_t* vm, char* out, int cap) {
    if (!vm || !out || cap <= 0) return 0;
    int n = 0;
    while (vm->output_pos < vm->output.size() && n < cap - 1) {
        out[n++] = vm->output[vm->output_pos++];
    }
    out[n] = 0;
    if (vm->output_pos == vm->output.size()) vm->output.clear(), vm->output_pos = 0;
    return n;
}

extern "C" int soda_vm_done(const soda_vm_t* vm) { return vm && vm->halted ? 1 : 0; }
extern "C" int soda_vm_waiting(const soda_vm_t* vm) { return vm && vm->waiting ? 1 : 0; }
extern "C" void soda_vm_stop(soda_vm_t* vm) { if (vm) vm->halted = true; }
extern "C" const char* soda_vm_error(const soda_vm_t* vm) { return vm ? vm->error.c_str() : "no vm"; }
