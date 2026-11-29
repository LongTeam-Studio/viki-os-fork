#ifndef GDT_H
#define GDT_H

#include <stdint.h>

/*
 * 64 位 GDT 布局：
 *  0x00: null
 *  0x08: kernel code (L=1, DPL=0)
 *  0x10: kernel data (DPL=0)
 *  0x18: user code   (L=1, DPL=3)
 *  0x20: user data   (DPL=3)
 *  0x28: TSS 低 8 字节 (占 slot 5)
 *  0x30: TSS 高 8 字节 (占 slot 6)
 *  0x38: 保留
 */
#define GDT_NULL 0
#define GDT_KERNEL_CODE 1
#define GDT_KERNEL_DATA 2
#define GDT_USER_CODE 3
#define GDT_USER_DATA 4
#define GDT_TSS 5

#define GDT_KERNEL_CODE_SEL (GDT_KERNEL_CODE << 3) /* 0x08 */
#define GDT_KERNEL_DATA_SEL (GDT_KERNEL_DATA << 3) /* 0x10 */
#define GDT_USER_CODE_SEL   ((GDT_USER_CODE << 3) | 3) /* 0x1B */
#define GDT_USER_DATA_SEL   ((GDT_USER_DATA << 3) | 3) /* 0x23 */
#define GDT_TSS_SEL         (GDT_TSS << 3) /* 0x28 */

/* 64 位段描述符占 8 字节 */
struct gdt_entry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_middle;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  base_high;
} __attribute__((packed));

/* 64 位 GDTR 指针，base 是 64 位虚拟地址 */
struct gdt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

void gdt_init(void);
void gdt_set_gate_raw(int num, uint64_t base, uint32_t limit, uint8_t access, uint8_t granularity);
void gdt_set_tss_gate(uint64_t base, uint32_t limit, uint8_t access, uint8_t gran);
extern void gdt_flush(struct gdt_ptr *ptr);

#endif
