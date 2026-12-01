/* lib.h - 用户态最小系统调用库 */
#ifndef SODA_USER_LIB_H
#define SODA_USER_LIB_H

#include "desktop.h"

long u_write(int fd, const void* buf, unsigned long len);
long u_exit(int code) __attribute__((noreturn));
long u_getpid(void);
long u_fork(void);
long u_wait(int* status);
long u_exec(const char* name);
long u_yield(void);
long u_sleep(unsigned long ms);

unsigned long u_strlen(const char* s);
void* memcpy(void* dst, const void* src, unsigned long n);
void* memset(void* dst, int c, unsigned long n);
int memcmp(const void* a, const void* b, unsigned long n);
unsigned long strlen(const char* s);
int strcmp(const char* a, const char* b);

#define U_O_RDONLY 0x0000
#define U_O_WRONLY 0x0001
#define U_O_RDWR   0x0002
#define U_O_CREAT  0x0040
#define U_O_TRUNC  0x0200

#define U_SEEK_SET 0
#define U_SEEK_CUR 1
#define U_SEEK_END 2

#define U_NAME_MAX 256

typedef struct {
    unsigned int type;
    unsigned int size;
    unsigned int cluster;
    char name[U_NAME_MAX];
} u_stat_t;

typedef struct {
    char name[U_NAME_MAX];
    unsigned char type;
    unsigned int size;
    unsigned int cluster;
} u_dirent_t;

long u_open(const char* path, int flags);
long u_read(int fd, void* buf, unsigned long len);
long u_close(int fd);
long u_seek(int fd, long offset, int whence);
long u_stat(const char* path, u_stat_t* st);
long u_readdir(int fd, u_dirent_t* de);
long u_mkdir(const char* path);
long u_unlink(const char* path);
long u_rename(const char* oldpath, const char* newpath);

long u_ipc_send(int to, const void* msg, unsigned long len);
long u_ipc_recv(void* msg, unsigned long len);
long u_wm_register(void);
long u_wm_pid(void);
long u_proc_alive(int pid);
long u_spawn(const char* name);
long u_reap(int pid);

long u_shm_create(unsigned long bytes);
long u_shm_map(int id);
long u_shm_release(int id);

long u_fb_info(soda_fb_info_t* info);
long u_fb_present(int x, int y, int w, int h, const void* pixels, unsigned int stride);
long u_key_poll(void);
long u_mouse_get(soda_mouse_t* mouse);
long u_rtc_get(soda_rtc_t* t);
long u_desktop_mode(int on);
long u_key_mods(void);
long u_uptime_ms(void);
long u_poweroff(void);

#define U_MOUNT_MAX 8
typedef struct {
    char path[32];
    char dev[16];
    char fs[16];
    unsigned int partition;
} u_mount_t;

long u_mounts(u_mount_t* out, int max);

#endif
