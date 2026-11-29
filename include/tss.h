#ifndef TSS_H
#define TSS_H

#include <stdint.h>

/*
 * 64 位 TSS 结构（Intel SDM Vol.3 Figure 8-11）
 * 共 104 字节。
 */
struct tss_entry {
    uint32_t reserved0;
    uint64_t rsp0;      /* ring3 -> ring0 时 CPU 自动加载的栈指针 */
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist1;      /* 中断栈表，可用于 Double Fault 等 */
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} __attribute__((packed));

void tss_init(uint64_t rsp0);
void tss_set_rsp0(uint64_t rsp0);

#endif
