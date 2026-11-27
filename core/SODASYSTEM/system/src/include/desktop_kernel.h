/* desktop_kernel.h - 内核桌面、共享内存和 IPC 接口 */
#ifndef SODA_DESKTOP_KERNEL_H
#define SODA_DESKTOP_KERNEL_H

#include "types.h"

struct process;

void desktop_init(void);

int  desktop_register_wm(struct process* p);
int  desktop_wm_pid(void);

long desktop_ipc_send(struct process* p, int to, uint64_t umsg);
long desktop_ipc_recv(struct process* p, uint64_t umsg);

long desktop_shm_create(struct process* p, unsigned int bytes);
long desktop_shm_map(struct process* p, int id);
long desktop_shm_release(struct process* p, int id);
void desktop_cleanup_process(struct process* p);

int  desktop_proc_alive(int pid);
int  desktop_reap(struct process* p, int pid);
int  desktop_spawn(struct process* p, const char* name);

int  desktop_fb_info(uint64_t ubuf);
long desktop_fb_present(struct process* p, int x, int y, int w, int h,
                       uint64_t ubuf, unsigned int stride);
int  desktop_key_poll(void);
int  desktop_mouse_get(uint64_t ubuf);
int  desktop_rtc_get(uint64_t ubuf);
void desktop_set_mode(int on);

#endif
