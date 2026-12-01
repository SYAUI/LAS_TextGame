/* syscall.c - 系统调用初始化与分发 */
#include "types.h"
#include "idt.h"
#include "process.h"
#include "sched.h"
#include "kernel.h"
#include "lib.h"
#include "vm.h"
#include "vfs.h"
#include "desktop_kernel.h"
#include "keyboard.h"
#include "clock.h"
#include "power.h"

#define MSR_EFER        0xC0000080ULL
#define MSR_STAR        0xC0000081ULL
#define MSR_LSTAR       0xC0000082ULL
#define MSR_FMASK       0xC0000084ULL

#define SYS_WRITE  1
#define SYS_EXIT   2
#define SYS_GETPID 3
#define SYS_FORK   4
#define SYS_WAIT   5
#define SYS_EXEC   6
#define SYS_YIELD  7
#define SYS_SLEEP  8
#define SYS_OPEN   9
#define SYS_READ   10
#define SYS_CLOSE  11
#define SYS_SEEK   12
#define SYS_STAT   13
#define SYS_READDIR 14
#define SYS_MKDIR  15
#define SYS_UNLINK 16
#define SYS_RENAME 17
#define SYS_IPC_SEND     18
#define SYS_IPC_RECV     19
#define SYS_WM_REGISTER  20
#define SYS_WM_PID       21
#define SYS_PROC_ALIVE   22
#define SYS_SPAWN        23
#define SYS_REAP         24
#define SYS_SHM_CREATE   25
#define SYS_SHM_MAP      26
#define SYS_SHM_RELEASE  27
#define SYS_FB_INFO      28
#define SYS_FB_PRESENT   29
#define SYS_KEY_POLL     30
#define SYS_MOUSE_GET    31
#define SYS_RTC_GET      32
#define SYS_DESKTOP_MODE 33
#define SYS_KEY_MODS     34
#define SYS_UPTIME_MS    35
#define SYS_POWEROFF     36
#define SYS_MOUNTS       37

extern void syscall_entry(void);
extern char __stack_top[];

uint64_t syscall_kernel_rsp;
uint64_t syscall_user_rsp;

static uint64_t read_msr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ __volatile__("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

static void write_msr(uint32_t msr, uint64_t value) {
    uint32_t lo = (uint32_t)value;
    uint32_t hi = (uint32_t)(value >> 32);
    __asm__ __volatile__("wrmsr" : : "c"(msr), "a"(lo), "d"(hi));
}

void syscall_init(void) {
    uint64_t efer = read_msr(MSR_EFER);
    write_msr(MSR_EFER, efer | 1);

    uint64_t star = ((uint64_t)0x20 << 48) | ((uint64_t)0x18 << 32);
    write_msr(MSR_STAR, star);
    write_msr(MSR_LSTAR, (uint64_t)(uintptr_t)syscall_entry);
    write_msr(MSR_FMASK, 0x44700);

    syscall_kernel_rsp = (uint64_t)(uintptr_t)__stack_top;
    syscall_user_rsp = 0;
}

static int copy_path(process_t* p, uint64_t uaddr, char* buf, size_t max) {
    if (!buf || max < 2) return -1;
    for (size_t i = 0; i < max - 1; i++) {
        if (copy_from_user(p, uaddr + i, &buf[i], 1) != 0) return -1;
        if (buf[i] == 0) return 0;
    }
    buf[max - 1] = 0;
    return 0;
}

static vfs_file_t* fd_file(process_t* p, int fd) {
    if (fd < 3 || fd >= PROCESS_MAX_FDS) return 0;
    return p->fds[fd];
}

static int fd_alloc(process_t* p, vfs_file_t* f) {
    for (int i = 3; i < PROCESS_MAX_FDS; i++) {
        if (!p->fds[i]) {
            p->fds[i] = f;
            return i;
        }
    }
    return -1;
}

static long sys_write(process_t* p, int fd, uint64_t ubuf, uint64_t len) {
    if (fd == 1 || fd == 2) {
        char buf[128];
        uint64_t done = 0;
        while (done < len) {
            size_t n = (size_t)(len - done);
            if (n > sizeof(buf)) n = sizeof(buf);
            if (copy_from_user(p, ubuf + done, buf, n) != 0) return -1;
            for (size_t i = 0; i < n; i++) terminal_putchar(buf[i]);
            done += n;
        }
        return (long)len;
    }

    vfs_file_t* f = fd_file(p, fd);
    if (!f) return -1;

    char buf[256];
    uint64_t done = 0;
    while (done < len) {
        size_t n = (size_t)(len - done);
        if (n > sizeof(buf)) n = sizeof(buf);
        if (copy_from_user(p, ubuf + done, buf, n) != 0) return -1;

        long w = vfs_write_file(f, buf, (uint32_t)n);
        if (w < 0) return -1;
        done += (uint64_t)w;
        if (w < (long)n) break;
    }
    return (long)done;
}

static long sys_read(process_t* p, int fd, uint64_t ubuf, uint64_t len) {
    vfs_file_t* f = fd_file(p, fd);
    if (!f || len == 0) return -1;

    char buf[256];
    uint64_t done = 0;
    while (done < len) {
        size_t n = (size_t)(len - done);
        if (n > sizeof(buf)) n = sizeof(buf);

        long r = vfs_read_file(f, buf, (uint32_t)n);
        if (r < 0) return -1;
        if (r == 0) break;
        if (copy_to_user(p, ubuf + done, buf, (size_t)r) != 0) return -1;
        done += (uint64_t)r;
        if (r < (long)n) break;
    }
    return (long)done;
}

regs_t* syscall_handler(regs_t* r) {
    process_t* p = process_current();
    if (!p) {
        r->rax = (uint64_t)-1;
        return r;
    }

    uint64_t nr = r->rax;

    switch (nr) {
        case SYS_WRITE:
            r->rax = (uint64_t)sys_write(p, (int)r->rdi, r->rsi, r->rdx);
            break;

        case SYS_EXIT:
            process_exit_current((int)r->rdi);
            break;

        case SYS_GETPID:
            r->rax = (uint64_t)p->pid;
            break;

        case SYS_FORK: {
            int child = process_fork(p, r);
            r->rax = (child < 0) ? (uint64_t)-1 : (uint64_t)child;
            break;
        }

        case SYS_WAIT: {
            int status = 0;
            int pid = process_wait(p, &status);
            if (pid < 0) {
                r->rax = (uint64_t)-1;
            } else {
                if (r->rdi && copy_to_user(p, r->rdi, &status, sizeof(status)) != 0) {
                    r->rax = (uint64_t)-1;
                } else {
                    r->rax = (uint64_t)pid;
                }
            }
            break;
        }

        case SYS_EXEC: {
            char name[64];
            uint64_t entry = 0, stack = 0;

            if (copy_path(p, r->rdi, name, sizeof(name)) != 0) {
                r->rax = (uint64_t)-1;
                return r;
            }

            int er = process_exec(p, name, &entry, &stack);
            if (er != 0) {
                if (er == -2) process_exit_current(-1);
                r->rax = (uint64_t)-1;
                break;
            }

            r->rip = entry;
            r->rsp = stack;
            r->rax = 0;
            r->rbx = 0;
            r->rbp = 0;
            r->rdi = 0;
            r->rsi = 0;
            r->rdx = 0;
            r->r8 = 0;
            r->r9 = 0;
            r->r10 = 0;
            break;
        }

        case SYS_YIELD:
            thread_yield();
            r->rax = 0;
            break;

        case SYS_SLEEP:
            thread_sleep_ms(r->rdi);
            r->rax = 0;
            break;

        case SYS_OPEN: {
            char path[128];
            if (copy_path(p, r->rdi, path, sizeof(path)) != 0) {
                r->rax = (uint64_t)-1;
                break;
            }
            vfs_file_t* f = vfs_open_path(path, (uint32_t)r->rsi);
            if (!f) {
                r->rax = (uint64_t)-1;
                break;
            }
            int fd = fd_alloc(p, f);
            if (fd < 0) {
                vfs_file_unref(f);
                r->rax = (uint64_t)-1;
            } else {
                r->rax = (uint64_t)fd;
            }
            break;
        }

        case SYS_READ:
            r->rax = (uint64_t)sys_read(p, (int)r->rdi, r->rsi, r->rdx);
            break;

        case SYS_CLOSE: {
            int fd = (int)r->rdi;
            vfs_file_t* f = fd_file(p, fd);
            if (!f) {
                r->rax = (uint64_t)-1;
            } else {
                p->fds[fd] = 0;
                vfs_file_unref(f);
                r->rax = 0;
            }
            break;
        }

        case SYS_SEEK: {
            vfs_file_t* f = fd_file(p, (int)r->rdi);
            if (!f) {
                r->rax = (uint64_t)-1;
            } else {
                long pos = vfs_seek_file(f, (int64_t)r->rsi, (int)r->rdx);
                r->rax = (pos < 0) ? (uint64_t)-1 : (uint64_t)pos;
            }
            break;
        }

        case SYS_STAT: {
            char path[128];
            vfs_stat_t st;
            if (copy_path(p, r->rdi, path, sizeof(path)) != 0 ||
                vfs_stat_path(path, &st) != VFS_OK ||
                copy_to_user(p, r->rsi, &st, sizeof(st)) != 0) {
                r->rax = (uint64_t)-1;
            } else {
                r->rax = 0;
            }
            break;
        }

        case SYS_READDIR: {
            vfs_file_t* f = fd_file(p, (int)r->rdi);
            vfs_dirent_t de;
            if (!f) {
                r->rax = (uint64_t)-1;
                break;
            }
            int rr = vfs_readdir_file(f, &de);
            if (rr < 0 || (rr == 1 && copy_to_user(p, r->rsi, &de, sizeof(de)) != 0)) {
                r->rax = (uint64_t)-1;
            } else {
                r->rax = (uint64_t)rr;
            }
            break;
        }

        case SYS_MKDIR: {
            char path[128];
            if (copy_path(p, r->rdi, path, sizeof(path)) != 0) {
                r->rax = (uint64_t)-1;
            } else {
                int rr = vfs_mkdir_path(path);
                r->rax = (rr == VFS_OK) ? 0 : (uint64_t)-1;
            }
            break;
        }

        case SYS_UNLINK: {
            char path[128];
            if (copy_path(p, r->rdi, path, sizeof(path)) != 0) {
                r->rax = (uint64_t)-1;
            } else {
                int rr = vfs_unlink_path(path);
                r->rax = (rr == VFS_OK) ? 0 : (uint64_t)-1;
            }
            break;
        }

        case SYS_RENAME: {
            char oldp[128], newp[128];
            if (copy_path(p, r->rdi, oldp, sizeof(oldp)) != 0 ||
                copy_path(p, r->rsi, newp, sizeof(newp)) != 0) {
                r->rax = (uint64_t)-1;
            } else {
                int rr = vfs_rename_path(oldp, newp);
                r->rax = (rr == VFS_OK) ? 0 : (uint64_t)-1;
            }
            break;
        }

        case SYS_IPC_SEND:
            r->rax = (uint64_t)desktop_ipc_send(p, (int)r->rdi, r->rsi);
            break;

        case SYS_IPC_RECV:
            r->rax = (uint64_t)desktop_ipc_recv(p, r->rdi);
            break;

        case SYS_WM_REGISTER:
            r->rax = (desktop_register_wm(p) == 0) ? 0 : (uint64_t)-1;
            break;

        case SYS_WM_PID:
            r->rax = (uint64_t)(int64_t)desktop_wm_pid();
            break;

        case SYS_PROC_ALIVE:
            r->rax = (uint64_t)desktop_proc_alive((int)r->rdi);
            break;

        case SYS_SPAWN: {
            char name[64];
            if (copy_path(p, r->rdi, name, sizeof(name)) != 0) {
                r->rax = (uint64_t)-1;
            } else {
                int pid = desktop_spawn(p, name);
                r->rax = (pid < 0) ? (uint64_t)-1 : (uint64_t)pid;
            }
            break;
        }

        case SYS_REAP: {
            int code = desktop_reap(p, (int)r->rdi);
            r->rax = (code < 0) ? (uint64_t)-1 : (uint64_t)code;
            break;
        }

        case SYS_SHM_CREATE: {
            long id = desktop_shm_create(p, (unsigned int)r->rdi);
            r->rax = (uint64_t)id;
            break;
        }

        case SYS_SHM_MAP: {
            long addr = desktop_shm_map(p, (int)r->rdi);
            r->rax = (uint64_t)addr;
            break;
        }

        case SYS_SHM_RELEASE:
            r->rax = (desktop_shm_release(p, (int)r->rdi) == 0) ?
                     0 : (uint64_t)-1;
            break;

        case SYS_FB_INFO:
            r->rax = (desktop_fb_info(r->rdi) == 0) ? 0 : (uint64_t)-1;
            break;

        case SYS_FB_PRESENT:
            r->rax = (uint64_t)desktop_fb_present(p, (int)r->rdi, (int)r->rsi,
                                                  (int)r->rdx, (int)r->r10,
                                                  r->r8, (unsigned int)r->r9);
            break;

        case SYS_KEY_POLL:
            r->rax = (uint64_t)(int64_t)desktop_key_poll();
            break;

        case SYS_MOUSE_GET:
            r->rax = (desktop_mouse_get(r->rdi) == 0) ? 0 : (uint64_t)-1;
            break;

        case SYS_RTC_GET:
            r->rax = (desktop_rtc_get(r->rdi) == 0) ? 0 : (uint64_t)-1;
            break;

        case SYS_DESKTOP_MODE:
            desktop_set_mode((int)r->rdi);
            r->rax = 0;
            break;

        case SYS_KEY_MODS:
            r->rax = (uint64_t)keyboard_get_mods();
            break;

        case SYS_UPTIME_MS:
            r->rax = (uint64_t)clock_ms();
            break;

        case SYS_POWEROFF:
            poweroff();
            r->rax = 0;
            break;

        case SYS_MOUNTS: {
            vfs_mount_info_t list[VFS_MAX_MOUNTS];
            int n = vfs_mount_count();
            int max = (int)r->rsi;
            if (n < 0) n = 0;
            if (n > VFS_MAX_MOUNTS) n = VFS_MAX_MOUNTS;
            if (max > 0 && n > max) n = max;
            for (int i = 0; i < n; i++)
                vfs_mount_info_at(i, &list[i]);
            if (copy_to_user(p, r->rdi, list,
                             (size_t)n * sizeof(vfs_mount_info_t)) != 0)
                r->rax = (uint64_t)-1;
            else
                r->rax = (uint64_t)n;
            break;
        }

        default:
            r->rax = (uint64_t)-1;
            break;
    }

    return r;
}
