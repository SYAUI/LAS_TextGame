/* soda-pv.h - SODA 与 SODA-VM 共享半虚拟化接口 */
#ifndef SODA_PV_H
#define SODA_PV_H

#define SODA_PV_CPUID_LEAF  0x40000000u
#define SODA_PV_SIGNATURE_EBX 0x41564F53u /* "SODA" */
#define SODA_PV_SIGNATURE_ECX 0x2020204Du /* "VM  " */
#define SODA_PV_SIGNATURE_EDX 0x00000000u
#define SODA_PV_VERSION     1u

#define SODA_PV_MMIO_BASE   0xF0000000u
#define SODA_PV_MMIO_SIZE   0x1000u

/* MMIO registers, 32-bit */
#define SODA_PV_REG_OUT     0x000u /* write low byte: console output */
#define SODA_PV_REG_IN      0x004u /* read: next input byte, 0 if empty */
#define SODA_PV_REG_STATUS  0x008u /* bit0 input available, bit1 halted */
#define SODA_PV_REG_CTRL    0x00Cu /* write 1: request shutdown */

typedef struct {
    unsigned int magic;
    unsigned short version;
    unsigned short flags;
    unsigned long long load_addr;
    unsigned long long entry;
    unsigned long long image_size;
    unsigned long long mem_size;
} soda_pv_image_t;

#define SODA_PV_IMAGE_MAGIC 0x314D5653u /* "SVM1" */

#endif
