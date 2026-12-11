/*
 * mmu.c - 64 位虚拟内存管理，阶段 1：只读查询
 *
 * 页表遍历（Intel SDM Vol.3 Figure 4-7）：
 *   虚拟地址 48 位有效：[47:39]PML4  [38:30]PDPT  [29:21]PD  [20:12]PT  [11:0]offset
 *   每级页表 512 项 × 8 字节 = 4KB
 *
 * 无递归映射，页表通过 phys_to_virt() 访问：
 *   page_table_vaddr = phys_to_virt(cr3 & PAGE_ADDR_MASK)
 *   下一级 = phys_to_virt(entry & PAGE_ADDR_MASK)
 */

#include "../include/mmu.h"
#include "../include/pmm.h"
#include "../include/vga.h"
#include "../include/port.h"

static inline uint64_t read_cr3(void) {
    uint64_t val;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(val));
    return val;
}

static inline uint64_t read_cr2(void) {
    uint64_t val;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(val));
    return val;
}

static inline void flush_tlb(void) {
    uint64_t val = read_cr3();
    __asm__ volatile ("mov %0, %%cr3" : : "r"(val) : "memory");
}

/*
 * vmm_get_phys - 遍历 4 级页表，返回 virt 对应的物理地址
 *
 * 遍历规则：
 *   - 每级先用 entry & PAGE_ADDR_MASK 取下一级表基址（物理），
 *     再 phys_to_virt 得到可访问的虚拟地址
 *   - PDPT/PD 层若 PAGE_HUGE=1，直接计算物理地址（1GB / 2MB 大页）
 *   - 任何一级 PRESENT=0 或遇到 NX 大页（非 2MB/1GB 情形）返回 0
 */
uint64_t vmm_get_phys(uint64_t virt) {
    uint64_t cr3 = read_cr3() & PAGE_ADDR_MASK;
    uint64_t *pml4 = (uint64_t *)phys_to_virt(cr3);

    uint64_t idx4 = (virt >> 39) & 0x1FF;
    uint64_t e4 = pml4[idx4];
    if (!(e4 & PAGE_PRESENT)) return 0;

    uint64_t *pdpt = (uint64_t *)phys_to_virt(e4 & PAGE_ADDR_MASK);
    uint64_t idx3 = (virt >> 30) & 0x1FF;
    uint64_t e3 = pdpt[idx3];
    if (!(e3 & PAGE_PRESENT)) return 0;
    if (e3 & PAGE_HUGE) {
        /* 1GB 大页 */
        return (e3 & 0x000FFFFFC0000000ULL) | (virt & 0x3FFFFFFF);
    }

    uint64_t *pd = (uint64_t *)phys_to_virt(e3 & PAGE_ADDR_MASK);
    uint64_t idx2 = (virt >> 21) & 0x1FF;
    uint64_t e2 = pd[idx2];
    if (!(e2 & PAGE_PRESENT)) return 0;
    if (e2 & PAGE_HUGE) {
        /* 2MB 大页 */
        return (e2 & 0x000FFFFFFFE00000ULL) | (virt & 0x1FFFFF);
    }

    uint64_t *pt = (uint64_t *)phys_to_virt(e2 & PAGE_ADDR_MASK);
    uint64_t idx1 = (virt >> 12) & 0x1FF;
    uint64_t e1 = pt[idx1];
    if (!(e1 & PAGE_PRESENT)) return 0;

    return (e1 & PAGE_ADDR_MASK) | (virt & 0xFFF);
}

/*
 * vmm_map_page - 在 0x40000000-0x7FFFFFFF 区建立 4KB 映射
 *
 * 该区域走 PML4[0] → PDPT[1]，当前 PDPT[1] 为空（未映射），
 * vmm_map_page 第一次遇到时自动分配 PD/PT。
 *
 * 关键：新分配的 PD/PT 必须清零（PMM 不保证清零）。
 *
 * 返回：0 成功；-1 失败（PMM 耗尽）
 */
int vmm_map_page(uint64_t virt, uint64_t phys, uint64_t flags) {
    /* B 方案限制：只允许在 0x40000000-0x7FFFFFFF 映射 */
    if (virt < 0x40000000ULL || virt >= 0x80000000ULL) {
        return -1;
    }

    uint64_t cr3 = read_cr3() & PAGE_ADDR_MASK;
    uint64_t *pml4 = (uint64_t *)phys_to_virt(cr3);

    /* PML4[0] 已存在（boot64h.S 建好），指向 PDPT */
    uint64_t e4 = pml4[0];
    if (!(e4 & PAGE_PRESENT)) return -1;
    uint64_t *pdpt = (uint64_t *)phys_to_virt(e4 & PAGE_ADDR_MASK);

    /* PDPT[1] 是动态映射区 */
    uint64_t idx3 = 1;
    uint64_t e3 = pdpt[idx3];
    if (!(e3 & PAGE_PRESENT)) {
        uint64_t new_pd = pmm_alloc_page();
        if (!new_pd) return -1;
        /* 清零新 PD（512 × 8 = 4KB）*/
        uint64_t *pd_clear = (uint64_t *)phys_to_virt(new_pd);
        for (int i = 0; i < PT_ENTRIES; i++) pd_clear[i] = 0;
        pdpt[idx3] = (new_pd & PAGE_ADDR_MASK) | PAGE_PRESENT | PAGE_RW;
        e3 = pdpt[idx3];
    }
    if (e3 & PAGE_HUGE) return -1;  /* B 区不应出现大页 */
    uint64_t *pd = (uint64_t *)phys_to_virt(e3 & PAGE_ADDR_MASK);

    /* PD 索引 */
    uint64_t idx2 = (virt >> 21) & 0x1FF;
    uint64_t e2 = pd[idx2];
    if (!(e2 & PAGE_PRESENT)) {
        uint64_t new_pt = pmm_alloc_page();
        if (!new_pt) return -1;
        uint64_t *pt_clear = (uint64_t *)phys_to_virt(new_pt);
        for (int i = 0; i < PT_ENTRIES; i++) pt_clear[i] = 0;
        pd[idx2] = (new_pt & PAGE_ADDR_MASK) | PAGE_PRESENT | PAGE_RW |
                   (flags & PAGE_USER);
        e2 = pd[idx2];
    }
    if (e2 & PAGE_HUGE) return -1;
    uint64_t *pt = (uint64_t *)phys_to_virt(e2 & PAGE_ADDR_MASK);

    /* 写 PTE */
    uint64_t idx1 = (virt >> 12) & 0x1FF;
    pt[idx1] = (phys & PAGE_ADDR_MASK) | flags;

    flush_tlb();
    return 0;
}

void vmm_split_kernel_1gb(void) {
    /* MMU-3 再实现，先占位 */
}
