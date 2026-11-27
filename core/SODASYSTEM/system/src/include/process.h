/* process.h - 用户进程与地址空间 */
#ifndef SODA_PROCESS_H
#define SODA_PROCESS_H

#include "types.h"
#include "idt.h"

#define USER_SPACE_BASE   0x0000008000000000ULL
#define USER_SPACE_TOP    0x0000008040000000ULL
#define USER_SPACE_LIMIT  0x0000008100000000ULL
#define USER_STACK_TOP    (USER_SPACE_BASE + 0x0000000000100000ULL)
#define USER_STACK_SIZE   (64 * 1024)
#define USER_PML4_INDEX   1

#define PROCESS_NAME_MAX  24
#define PROCESS_MAX       64
#define PROCESS_MAX_FDS   16
#define PROCESS_MAX_SHM   8

#define PROC_RUNNING 0
#define PROC_ZOMBIE  1

typedef struct process {
    int      pid;
    int      parent_pid;
    int      state;
    int      exit_code;
    uint64_t pml4_phys;
    uint64_t* pml4;
    uint64_t entry;
    uint64_t stack_top;
    uint64_t thread_id;
    struct vfs_file* fds[PROCESS_MAX_FDS];
    int      shm_ids[PROCESS_MAX_SHM];
    char     name[PROCESS_NAME_MAX];
    struct process* next;
} process_t;

void process_init(void);

process_t* process_current(void);
process_t* process_find(int pid);

int elf_load_image(process_t* p, const uint8_t* data, size_t size);
int process_create_from_image(const char* image, const char* name);
int process_create_from_image_parent(const char* image, const char* name,
                                     int parent_pid);
int process_create_from_file(const char* path, const char* name);
int process_create_from_file_parent(const char* path, const char* name,
                                    int parent_pid);
int process_fork(process_t* parent, const regs_t* regs);
int process_exec(process_t* p, const char* image,
                 uint64_t* entry, uint64_t* stack);
int process_wait(process_t* parent, int* status);
void process_exit_current(int code) __attribute__((noreturn));
void process_free(process_t* p);

int user_image_lookup(const char* name, const uint8_t** data, size_t* size);

int copy_from_user(process_t* p, uint64_t uaddr, void* kbuf, size_t len);
int copy_to_user(process_t* p, uint64_t uaddr, const void* kbuf, size_t len);

#endif
