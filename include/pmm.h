/*
 * pmm.h - 物理内存管理器（Bitmap 页帧分配器）
 *
 * 64 位版本：位图、分配/释放逻辑与 32 位相同。
 * 区别：
 *   - 地址用 uint64_t（物理地址）
 *   - kernel_phys_end 由 boot 传参，不再依赖跨 ELF 符号
 *   - pmm_alloc_page 返回物理地址（uint64_t），调用者需经 MMU 映射后才能访问
 */

#ifndef PMM_H
#define PMM_H

#include <stdint.h>

#define PMM_PAGE_SIZE   4096
#define PMM_PAGE_SHIFT  12

/* multiboot_info_addr: multiboot2 信息结构体物理地址
 * kernel_phys_end:     内核物理结束地址（由 boot32h.ld 算出，boot 传参）*/
void pmm_init(uint32_t multiboot_info_addr, uint32_t kernel_phys_end);

/* 分配一个 4KiB 物理页，返回物理地址；失败返回 0。
 * 注意：返回的是物理地址，higher-half 下需经 MMU 映射才能解引用 */
uint64_t pmm_alloc_page(void);

/* 释放一个 4KiB 物理页（参数是物理地址） */
void pmm_free_page(uint64_t page);

/* 物理页统计 */
unsigned int pmm_total_pages(void);
unsigned int pmm_free_pages(void);
void pmm_dump_stats(void);

#endif
