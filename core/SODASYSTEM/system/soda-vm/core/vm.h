/* vm.h - SODA-VM core public API (C ABI) */
#ifndef SODA_VM_H
#define SODA_VM_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct soda_vm soda_vm_t;

soda_vm_t* soda_vm_create(uint32_t memory_mb);
void soda_vm_destroy(soda_vm_t* vm);
int soda_vm_load(soda_vm_t* vm, const void* image, size_t size);
int soda_vm_set_disk(soda_vm_t* vm, const void* image, size_t size);
int soda_vm_run(soda_vm_t* vm, int max_cycles);
int soda_vm_feed_line(soda_vm_t* vm, const char* line);
int soda_vm_read_output(soda_vm_t* vm, char* out, int cap);
int soda_vm_done(const soda_vm_t* vm);
int soda_vm_waiting(const soda_vm_t* vm);
void soda_vm_stop(soda_vm_t* vm);
const char* soda_vm_error(const soda_vm_t* vm);

#ifdef __cplusplus
}
#endif

#endif
