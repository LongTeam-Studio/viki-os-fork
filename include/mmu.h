/*
 * mmu.h - 64 位虚拟内存管理（4 级页表）
 *
 * 与 32 位 dev 的关键差异：
 *   - 页表项 8 字节（PML4/PDPT/PD/PT 每级 512 项）
 *   - 不用递归映射：PDPT[3] 已映射 0xC0000000-0xFFFFFFFF → 物理 0-1GB
 *     所以 phys_to_virt(paddr) = paddr + 0xC0000000
 *   - PML4[0]    → PDPT（identity 0-1GB，仅供 32 位 wrapper 和极早期用）
 *   - PML4[384]  → 0xC0000000-0xFFFFFFFF → 物理 0（内核 higher-half）
 */

#ifndef MMU_H
#define MMU_H

#include <stdint.h>

#define PAGE_SIZE   4096ULL
#define PAGE_SHIFT  12

#define KERNEL_VMA  0xC0000000ULL

/* 64 位页表项数量：每级 512 项 */
#define PT_ENTRIES  512

/* 页表项标志位（PML4/PDPT/PD/PT 共用低 12 位） */
#define PAGE_PRESENT    0x001ULL
#define PAGE_RW         0x002ULL
#define PAGE_USER       0x004ULL
#define PAGE_WRITETHRU  0x008ULL
#define PAGE_NOCACHE    0x010ULL
#define PAGE_ACCESSED   0x020ULL
#define PAGE_DIRTY      0x040ULL
#define PAGE_HUGE       0x080ULL   /* PDPT/PD 中=1 表示大页 */
#define PAGE_GLOBAL     0x100ULL
#define PAGE_NX         (1ULL << 63)  /* No-Execute（需 EFER.NXE）*/

/* 物理地址掩码（低 12 位是 flags，高 52 位是地址） */
#define PAGE_ADDR_MASK  0x000FFFFFFFFFF000ULL

/* virt/phys 转换（higher-half 下 PDPT[3] 恒等偏移 0xC0000000） */
static inline uint64_t phys_to_virt(uint64_t paddr) {
    return paddr + KERNEL_VMA;
}
static inline uint64_t virt_to_phys_kernel(uint64_t vaddr) {
    return vaddr - KERNEL_VMA;
}

/* 遍历 4 级页表，返回虚拟地址对应的物理地址；无映射返回 0 */
uint64_t vmm_get_phys(uint64_t virt);

/* 拆 PDPT[3] 的 1GB 大页为 512 个 2MB 页（MMU-3，暂未实现） */
int  vmm_map_page(uint64_t virt, uint64_t phys, uint64_t flags);
void vmm_split_kernel_1gb(void);

#endif
