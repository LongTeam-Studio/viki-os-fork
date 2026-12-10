/* boot/boot64h.S - multiboot2 higher-half 64 位引导
 * .boot 段物理 1MB（multiboot2 头 + 32位引导 + 页表）
 * .kernel64 段物理 2MB，VMA 0xC0200000
 * 页表: PML4[0]->PDPT, PDPT[0]=1GB大页物理0(identity), PDPT[3]=1GB大页0xC0000000->物理0
 */
#define ASM_FILE 1
#include "../include/multiboot2.h"

.set KERNEL_VMA, 0xC0000000
.set STACK_SIZE, 0x4000

.section .multiboot
.align MULTIBOOT_HEADER_ALIGN
multiboot_header:
    .long MULTIBOOT2_HEADER_MAGIC
    .long MULTIBOOT_ARCHITECTURE_I386
    .long multiboot_header_end - multiboot_header
    .long -(MULTIBOOT2_HEADER_MAGIC + MULTIBOOT_ARCHITECTURE_I386 + (multiboot_header_end - multiboot_header))
    .align 8
    .short MULTIBOOT_HEADER_TAG_INFORMATION_REQUEST
    .short 0
    .long 16
    .long MULTIBOOT_TAG_TYPE_BASIC_MEMINFO
    .long MULTIBOOT_TAG_TYPE_MMAP
    .align 8
    .short MULTIBOOT_HEADER_TAG_END
    .short 0
    .long 8
multiboot_header_end:

.section .boot, "ax"
.code32
.global _start
_start:
    cli
    cld
    movl $boot_stack_top, %esp

    /* 保存 multiboot 参数到全局变量（物理 1MB 段，identity 映射可访问） */
    movl %eax, mb_magic
    movl %ebx, mb_info

    /* 建页表：PML4/PDPT，1GB 大页 */
    leal pml4, %edi
    xorl %eax, %eax
    movl $(4096/4), %ecx
    rep stosl
    leal pdpt, %edi
    xorl %eax, %eax
    movl $(4096/4), %ecx
    rep stosl

    /* PML4[0] = PDPT | 0x3 */
    leal pdpt, %eax
    orl $0x3, %eax
    movl %eax, pml4

    /* PDPT[0] = 0 | 0x83（1GB 大页，identity 0-1GB） */
    movl $0x83, pdpt
    /* PDPT[3] = 0 | 0x83（1GB 大页，0xC0000000→物理 0） */
    movl $0x83, pdpt + 24

    /* 开 PAE */
    movl %cr4, %eax
    orl $0x20, %eax
    movl %eax, %cr4

    /* CR3 = PML4 物理地址 */
    movl $pml4, %eax
    movl %eax, %cr3

    /* EFER.LME = 1 */
    movl $0xC0000080, %ecx
    rdmsr
    orl $0x100, %eax
    wrmsr

    /* 加载 GDT（含 32 位代码段 0x18 和 64 位代码段 0x08） */
    lgdt gdt_ptr
    pushl $0x18
    pushl $1f
    lretl
1:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw %ax, %fs
    movw %ax, %gs

    /* 开分页 */
    movl %cr0, %eax
    orl $0x80000001, %eax
    movl %eax, %cr0

    /* 读回 multiboot 参数到 eax/ebx（lret 不改通用寄存器） */
    movl mb_magic, %eax
    movl mb_info, %ebx

    /* 跳 64 位：push CS=0x08 + push 0xC0200000 + lret */
    /* 通过 %ecx 把 _kernel_phys_end 传给 64 位入口 */
    movl $_kernel_phys_end, %ecx

    pushl $0x08
    pushl $0xC0200000
    lretl

.section .boot.bss, "aw"
.align 4096
pml4:  .skip 4096
pdpt:  .skip 4096
.align 16
boot_stack_bottom: .skip STACK_SIZE
.global boot_stack_top
boot_stack_top:

.section .boot.data, "aw"
.align 8
gdt64:
    .quad 0x0000000000000000        /* 0x00 null */
    .quad 0x00AF9A000000FFFF        /* 0x08 64-bit code L=1 */
    .quad 0x00CF92000000FFFF        /* 0x10 data */
    .quad 0x00CF9A000000FFFF        /* 0x18 32-bit code D=1 */
gdt64_end:
gdt_ptr:
    .word gdt64_end - gdt64 - 1
    .long gdt64

.section .boot.data, "aw"
.global mb_magic
.global mb_info
mb_magic: .long 0
mb_info:  .long 0
