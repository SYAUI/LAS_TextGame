/* lib.c - 用户态系统调用封装 */
#include "lib.h"

static inline long syscall6(long nr, long a, long b, long c,
                           long d, long e, long f) {
    long ret;
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    register long r9 __asm__("r9") = f;
    __asm__ __volatile__("syscall"
                         : "=a"(ret)
                         : "a"(nr), "D"(a), "S"(b), "d"(c),
                           "r"(r10), "r"(r8), "r"(r9)
                         : "rcx", "r11", "memory");
    return ret;
}

static inline long syscall3(long nr, long a, long b, long c) {
    long ret;
    __asm__ __volatile__("syscall"
                         : "=a"(ret)
                         : "a"(nr), "D"(a), "S"(b), "d"(c)
                         : "rcx", "r11", "memory");
    return ret;
}

long u_write(int fd, const void* buf, unsigned long len) {
    return syscall3(1, (long)fd, (long)buf, (long)len);
}

long u_exit(int code) {
    syscall3(2, (long)code, 0, 0);
    for (;;) __asm__ __volatile__("hlt");
}

long u_getpid(void) {
    return syscall3(3, 0, 0, 0);
}

long u_fork(void) {
    return syscall3(4, 0, 0, 0);
}

long u_wait(int* status) {
    return syscall3(5, (long)status, 0, 0);
}

long u_exec(const char* name) {
    return syscall3(6, (long)name, 0, 0);
}

long u_yield(void) {
    return syscall3(7, 0, 0, 0);
}

long u_sleep(unsigned long ms) {
    return syscall3(8, (long)ms, 0, 0);
}

long u_open(const char* path, int flags) {
    return syscall3(9, (long)path, (long)flags, 0);
}

long u_read(int fd, void* buf, unsigned long len) {
    return syscall3(10, (long)fd, (long)buf, (long)len);
}

long u_close(int fd) {
    return syscall3(11, (long)fd, 0, 0);
}

long u_seek(int fd, long offset, int whence) {
    return syscall3(12, (long)fd, offset, (long)whence);
}

long u_stat(const char* path, u_stat_t* st) {
    return syscall3(13, (long)path, (long)st, 0);
}

long u_readdir(int fd, u_dirent_t* de) {
    return syscall3(14, (long)fd, (long)de, 0);
}

long u_mkdir(const char* path) {
    return syscall3(15, (long)path, 0, 0);
}

long u_unlink(const char* path) {
    return syscall3(16, (long)path, 0, 0);
}

long u_rename(const char* oldpath, const char* newpath) {
    return syscall3(17, (long)oldpath, (long)newpath, 0);
}

long u_ipc_send(int to, const void* msg, unsigned long len) {
    return syscall3(18, (long)to, (long)msg, (long)len);
}

long u_ipc_recv(void* msg, unsigned long len) {
    return syscall3(19, (long)msg, (long)len, 0);
}

long u_wm_register(void) {
    return syscall3(20, 0, 0, 0);
}

long u_wm_pid(void) {
    return syscall3(21, 0, 0, 0);
}

long u_proc_alive(int pid) {
    return syscall3(22, (long)pid, 0, 0);
}

long u_spawn(const char* name) {
    return syscall3(23, (long)name, 0, 0);
}

long u_reap(int pid) {
    return syscall3(24, (long)pid, 0, 0);
}

long u_shm_create(unsigned long bytes) {
    return syscall3(25, (long)bytes, 0, 0);
}

long u_shm_map(int id) {
    return syscall3(26, (long)id, 0, 0);
}

long u_shm_release(int id) {
    return syscall3(27, (long)id, 0, 0);
}

long u_fb_info(soda_fb_info_t* info) {
    return syscall3(28, (long)info, 0, 0);
}

long u_fb_present(int x, int y, int w, int h, const void* pixels, unsigned int stride) {
    return syscall6(29, (long)x, (long)y, (long)w, (long)h,
                    (long)pixels, (long)stride);
}

long u_key_poll(void) {
    return syscall3(30, 0, 0, 0);
}

long u_mouse_get(soda_mouse_t* mouse) {
    return syscall3(31, (long)mouse, 0, 0);
}

long u_rtc_get(soda_rtc_t* t) {
    return syscall3(32, (long)t, 0, 0);
}

long u_desktop_mode(int on) {
    return syscall3(33, (long)on, 0, 0);
}

long u_key_mods(void) {
    return syscall3(34, 0, 0, 0);
}

long u_uptime_ms(void) {
    return syscall3(35, 0, 0, 0);
}

long u_poweroff(void) {
    return syscall3(36, 0, 0, 0);
}

long u_mounts(u_mount_t* out, int max) {
    if (!out || max <= 0) return -1;
    return syscall3(37, (long)out, (long)max, 0);
}

unsigned long u_strlen(const char* s) {
    unsigned long n = 0;
    while (s[n]) n++;
    return n;
}


void* memcpy(void* dst, const void* src, unsigned long n) {
    unsigned char* d = (unsigned char*)dst;
    const unsigned char* s = (const unsigned char*)src;
    for (unsigned long i = 0; i < n; i++) d[i] = s[i];
    return dst;
}

void* memset(void* dst, int c, unsigned long n) {
    unsigned char* d = (unsigned char*)dst;
    for (unsigned long i = 0; i < n; i++) d[i] = (unsigned char)c;
    return dst;
}

int memcmp(const void* a, const void* b, unsigned long n) {
    const unsigned char* x = (const unsigned char*)a;
    const unsigned char* y = (const unsigned char*)b;
    for (unsigned long i = 0; i < n; i++) {
        if (x[i] != y[i]) return (int)x[i] - (int)y[i];
    }
    return 0;
}

unsigned long strlen(const char* s) {
    unsigned long n = 0;
    while (s && s[n]) n++;
    return n;
}


int strcmp(const char* a, const char* b) {
    while (*a && *a == *b) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
