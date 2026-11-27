/* desktop.c - 内核共享内存、桌面 IPC、输入与帧提交 */
#include "desktop_kernel.h"
#include "desktop.h"
#include "process.h"
#include "vm.h"
#include "pmm.h"
#include "lib.h"
#include "spinlock.h"
#include "sched.h"
#include "fb.h"
#include "mouse.h"
#include "keyboard.h"
#include "rtc.h"

#define DESKTOP_SHM_PAGES  (SODA_SHM_MAX_BYTES / 4096u)
#define DESKTOP_IPC_SLOTS  128
#define DESKTOP_ROW_PIXELS 1920u

typedef struct {
    int used;
    int id;
    int refs;
    unsigned int size;
    unsigned int pages;
    uint64_t phys[DESKTOP_SHM_PAGES];
} desktop_shm_t;

typedef struct {
    int used;
    int to;
    soda_msg_t msg;
} desktop_ipc_slot_t;

static desktop_shm_t shms[SODA_SHM_MAX];
static desktop_ipc_slot_t ipc_slots[DESKTOP_IPC_SLOTS];
static spinlock_t desktop_lock = SPINLOCK_INIT;
static int desktop_wm = -1;
static uint32_t desktop_rows[DESKTOP_ROW_PIXELS];

static uint64_t shm_addr(int id) {
    if (id < 1 || id > SODA_SHM_MAX) return 0;
    return SODA_SHM_BASE + (uint64_t)(id - 1) * SODA_SHM_STRIDE;
}

static void shm_free_frames(desktop_shm_t* s) {
    for (unsigned int i = 0; i < s->pages; i++) {
        if (s->phys[i] && pmm_frame_is_allocated(s->phys[i])) {
            pmm_free_frame(s->phys[i]);
        }
        s->phys[i] = 0;
    }
    s->used = 0;
    s->refs = 0;
    s->size = 0;
    s->pages = 0;
    s->id = 0;
}

static int shm_map_into(process_t* p, desktop_shm_t* s) {
    uint64_t addr = shm_addr(s->id);
    for (unsigned int i = 0; i < s->pages; i++) {
        if (vm_map_in(p->pml4, addr + (uint64_t)i * 4096,
                      s->phys[i], 4096,
                      VM_PRESENT | VM_WRITE | VM_USER) != VM_OK) {
            if (i > 0) vm_unmap_user(p->pml4, addr, (uint64_t)i * 4096);
            return -1;
        }
    }
    return 0;
}

void desktop_init(void) {
    spin_init(&desktop_lock);
    desktop_wm = -1;
    for (int i = 0; i < SODA_SHM_MAX; i++) {
        memset(&shms[i], 0, sizeof(shms[i]));
    }
    for (int i = 0; i < DESKTOP_IPC_SLOTS; i++) {
        ipc_slots[i].used = 0;
    }
}

int desktop_register_wm(process_t* p) {
    if (!p) return -1;
    uint64_t flags = spin_lock_irqsave(&desktop_lock);
    if (desktop_wm >= 0 && desktop_wm != p->pid) {
        spin_unlock_irqrestore(&desktop_lock, flags);
        return -1;
    }
    desktop_wm = p->pid;
    spin_unlock_irqrestore(&desktop_lock, flags);
    return 0;
}

int desktop_wm_pid(void) {
    return desktop_wm;
}

long desktop_ipc_send(process_t* from, int to, uint64_t umsg) {
    if (!from || !umsg || to <= 0 || to == from->pid) return -1;

    soda_msg_t msg;
    if (copy_from_user(from, umsg, &msg, sizeof(msg)) != 0) return -1;
    msg.from = from->pid;

    uint64_t flags = spin_lock_irqsave(&desktop_lock);
    for (int i = 0; i < DESKTOP_IPC_SLOTS; i++) {
        if (!ipc_slots[i].used) {
            ipc_slots[i].used = 1;
            ipc_slots[i].to = to;
            ipc_slots[i].msg = msg;
            spin_unlock_irqrestore(&desktop_lock, flags);
            return 0;
        }
    }
    spin_unlock_irqrestore(&desktop_lock, flags);
    return -1;
}

long desktop_ipc_recv(process_t* p, uint64_t umsg) {
    if (!p || !umsg) return -1;

    soda_msg_t msg;
    int found = 0;
    uint64_t flags = spin_lock_irqsave(&desktop_lock);
    for (int i = 0; i < DESKTOP_IPC_SLOTS; i++) {
        if (ipc_slots[i].used && ipc_slots[i].to == p->pid) {
            msg = ipc_slots[i].msg;
            ipc_slots[i].used = 0;
            found = 1;
            break;
        }
    }
    spin_unlock_irqrestore(&desktop_lock, flags);

    if (!found) return 0;
    if (copy_to_user(p, umsg, &msg, sizeof(msg)) != 0) {
        return -1;
    }
    return 1;
}

static void ipc_purge(int pid) {
    for (int i = 0; i < DESKTOP_IPC_SLOTS; i++) {
        if (ipc_slots[i].used &&
            (ipc_slots[i].to == pid || ipc_slots[i].msg.from == pid)) {
            ipc_slots[i].used = 0;
        }
    }
}

long desktop_shm_create(process_t* p, unsigned int bytes) {
    if (!p || bytes == 0 || bytes > SODA_SHM_MAX_BYTES) return -1;

    unsigned int pages = (bytes + 4095u) / 4096u;
    uint64_t flags = spin_lock_irqsave(&desktop_lock);

    int slot = -1;
    for (int i = 0; i < SODA_SHM_MAX; i++) {
        if (!shms[i].used) { slot = i; break; }
    }
    if (slot < 0) {
        spin_unlock_irqrestore(&desktop_lock, flags);
        return -1;
    }

    desktop_shm_t* s = &shms[slot];
    memset(s, 0, sizeof(*s));
    s->used = 1;
    s->id = slot + 1;
    s->refs = 1;
    s->size = bytes;
    s->pages = pages;

    int ok = 1;
    for (unsigned int i = 0; i < pages; i++) {
        uint64_t frame = pmm_alloc_frame();
        if (!frame) { ok = 0; break; }
        s->phys[i] = frame;
        memset((void*)(uintptr_t)frame, 0, 4096);
    }

    if (ok) {
        if (shm_map_into(p, s) != 0) ok = 0;
    }

    if (!ok) {
        shm_free_frames(s);
        spin_unlock_irqrestore(&desktop_lock, flags);
        return -1;
    }

    p->shm_ids[s->id - 1] = s->id;
    spin_unlock_irqrestore(&desktop_lock, flags);
    return s->id;
}

long desktop_shm_map(process_t* p, int id) {
    if (!p || id < 1 || id > SODA_SHM_MAX) return -1;
    uint64_t flags = spin_lock_irqsave(&desktop_lock);
    desktop_shm_t* s = &shms[id - 1];
    if (!s->used || s->id != id) {
        spin_unlock_irqrestore(&desktop_lock, flags);
        return -1;
    }
    if (p->shm_ids[id - 1] == id) {
        uint64_t addr = shm_addr(id);
        spin_unlock_irqrestore(&desktop_lock, flags);
        return (long)addr;
    }
    int mr = shm_map_into(p, s);
    if (mr != 0) {
        spin_unlock_irqrestore(&desktop_lock, flags);
        return -1;
    }
    s->refs++;
    p->shm_ids[id - 1] = id;
    spin_unlock_irqrestore(&desktop_lock, flags);
    return (long)shm_addr(id);
}

long desktop_shm_release(process_t* p, int id) {
    if (!p || id < 1 || id > SODA_SHM_MAX) return -1;
    uint64_t flags = spin_lock_irqsave(&desktop_lock);
    desktop_shm_t* s = &shms[id - 1];
    if (!s->used || s->id != id || p->shm_ids[id - 1] != id) {
        spin_unlock_irqrestore(&desktop_lock, flags);
        return -1;
    }

    vm_unmap_user(p->pml4, shm_addr(id), (uint64_t)s->pages * 4096);
    p->shm_ids[id - 1] = 0;
    s->refs--;
    if (s->refs <= 0) shm_free_frames(s);
    spin_unlock_irqrestore(&desktop_lock, flags);
    return 0;
}

void desktop_cleanup_process(process_t* p) {
    if (!p) return;
    for (int id = 1; id <= SODA_SHM_MAX; id++) {
        if (p->shm_ids[id - 1] == id) {
            desktop_shm_release(p, id);
        }
    }
    uint64_t flags = spin_lock_irqsave(&desktop_lock);
    ipc_purge(p->pid);
    if (desktop_wm == p->pid) desktop_wm = -1;
    spin_unlock_irqrestore(&desktop_lock, flags);
}

int desktop_proc_alive(int pid) {
    process_t* p = process_find(pid);
    if (!p) return 0;
    return p->state != PROC_ZOMBIE;
}

int desktop_reap(process_t* p, int pid) {
    if (!p || pid <= 0 || pid == p->pid) return -1;
    process_t* child = process_find(pid);
    if (!child || child->parent_pid != p->pid) return -1;
    if (child->state != PROC_ZOMBIE) return 0;

    int code = 0;
    if (thread_join(child->thread_id, &code) != 0) return -1;
    process_free(child);
    return code;
}

int desktop_spawn(process_t* p, const char* name) {
    if (!p || !name) return -1;
    int pid = process_create_from_image_parent(name, name, p->pid);
    if (pid < 0) {
        pid = process_create_from_file_parent(name, name, p->pid);
    }
    return pid;
}

int desktop_fb_info(uint64_t ubuf) {
    if (!ubuf || !fb_active()) return -1;
    soda_fb_info_t info;
    info.width = fb_width_px();
    info.height = fb_height_px();
    info.pitch = fb_pitch_bytes();
    info.bpp = 32;
    process_t* p = process_current();
    if (!p) return -1;
    return copy_to_user(p, ubuf, &info, sizeof(info));
}

long desktop_fb_present(process_t* p, int x, int y, int w, int h,
                        uint64_t ubuf, unsigned int stride) {
    if (!p || !ubuf || !fb_active()) return -1;
    if (w <= 0 || h <= 0 || stride < (unsigned int)w * 4u) return -1;
    if ((unsigned int)w > DESKTOP_ROW_PIXELS) return -1;

    int fbw = (int)fb_width_px();
    int fbh = (int)fb_height_px();
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > fbw) w = fbw - x;
    if (y + h > fbh) h = fbh - y;
    if (w <= 0 || h <= 0) return 0;

    for (int row = 0; row < h; row++) {
        uint64_t src = ubuf + (uint64_t)(y + row) * stride + (uint64_t)x * 4u;
        if (copy_from_user(p, src, desktop_rows,
                           (size_t)w * 4u) != 0) return -1;
        fb_blit((unsigned int)x, (unsigned int)(y + row),
                (unsigned int)w, 1, desktop_rows, (unsigned int)w * 4u);
    }
    return 0;
}

int desktop_key_poll(void) {
    return keyboard_getchar();
}

int desktop_mouse_get(uint64_t ubuf) {
    process_t* p = process_current();
    if (!p || !ubuf) return -1;
    soda_mouse_t m;
    mouse_get_state(&m.x, &m.y, &m.buttons);
    return copy_to_user(p, ubuf, &m, sizeof(m));
}

int desktop_rtc_get(uint64_t ubuf) {
    process_t* p = process_current();
    if (!p || !ubuf) return -1;
    soda_rtc_t t;
    rtc_time_t r;
    rtc_read(&r);
    t.year = r.year;
    t.month = r.month;
    t.day = r.day;
    t.hour = r.hour;
    t.minute = r.minute;
    t.second = r.second;
    t.valid = r.valid;
    return copy_to_user(p, ubuf, &t, sizeof(t));
}

void desktop_set_mode(int on) {
    mouse_set_desktop_mode(on);
    if (on) fb_mouse_hide();
}
