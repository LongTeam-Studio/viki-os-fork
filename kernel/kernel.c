#include "../include/multiboot2.h"
#include "../include/vga.h"
#include "../include/kmalloc.h"
#include "../include/gdt.h"
#include "../include/interrupt.h"
#include "../include/memory.h"
#include "../include/pmm.h"
#include "../include/mmu.h"
#include "tss.h" //注意，此处用于TSS
#include "syscall.h"  //新增syscall
#include "keyboard.h"
#include "process.h"
#include "../include/ata.h" //这个不必多言
#include "../include/ext2.h"
#include "../include/elf.h" //基础ext2

extern uint8_t boot_stack_top[];   /* 来自 boot.S，引导栈顶 */
extern void enter_ring3(uint32_t entry, uint32_t stack_top);
extern void user_entry(void);

/*
 *
 *
 *
 * 多线程处理，不知道咋写介绍，就当做手工水印，空着~(笑
 *
 *
 *
 */

static void thread_a(void) {
    while (1) {
        vga_putc('A');
    }
}

static void thread_b(void) {
    while (1) {
        vga_putc('B');
    }
}

static void idle(void) {
    while (1) {
        __asm__ volatile ("hlt");
    }
}

/*
 * kernel_main - 内核主函数（C 语言入口）
 *
 * 启动流程：
 *   1. boot.S 在物理地址 1MB 设置初始页表，开启分页，
 *      跳转到高半核虚拟地址 0xC0100000+ 调用本函数
 *   2. 本函数依次初始化各子系统：VGA、GDT、中断、PMM、VMM
 *   3. 此后内核运行在高半核虚拟地址空间，用户态地址（0-3GB）预留
 *
 * 参数：
 *   magic - multiboot2 引导魔数，用于验证引导方式正确性
 *   addr  - multiboot2 信息结构体地址（物理地址，identity 映射保证可访问）
 */
void kernel_main(unsigned int magic, unsigned int addr) {
    /* 检查是否由 multiboot2 兼容的引导程序加载 */
    if (magic != MULTIBOOT2_BOOTLOADER_MAGIC) {
        return;
    }

    /* 初始化 VGA 文本输出模块（此时分页已开启，VGA 映射在高半核地址） */
    vga_init();

    /* 初始化串口，用于 QEMU 自动化输出验证 */
    serial_init();

    kprintf("Hi, I'm VIKI OS...\n");
    kprintf("Magic: 0x%x, Info Addr: 0x%x\n", magic, addr);

    /* 初始化 GDT（在高半核地址下工作，段描述符 base=0，依赖分页映射） */
    gdt_init();
    kprintf("GDT initialized successfully!\n");

    /* 初始化 TSS：esp0 指向引导栈顶，ring3 进 ring0 时 CPU 会自动切换到这个栈 */
    tss_init((uint32_t)boot_stack_top);
    kprintf("TSS initialized successfully!\n");

    /* 初始化中断系统：IDT + 8259 PIC + 异常/中断处理函数 */
    interrupt_init();
    kprintf("Interrupt subsystem initialized successfully!\n");
    syscall_init();
    syscall_selftest();
    keyboard_init();
    kprintf("Keyboard initialized.\n");
    /* 打印 multiboot2 提供的物理内存布局 */
    memory_print_map(addr);

    /* 初始化物理内存管理器（基于 multiboot2 内存映射建立位图） */
    pmm_init(addr);
    kprintf("Physical memory manager initialized.\n");
    pmm_dump_stats();

    /* 简单分配测试：验证物理页分配/释放 */
    {
        void *p1, *p2;

        p1 = pmm_alloc_page();
        p2 = pmm_alloc_page();
        kprintf("pmm_alloc_page: p1=%p, p2=%p\n", p1, p2);
        pmm_dump_stats();

        pmm_free_page(p1);
        pmm_dump_stats();
        pmm_free_page(p2);
        pmm_dump_stats();
    }

    /*
     * 初始化虚拟内存管理
     * 验证分页已开启、高半核映射生效、递归映射可用
     * 并演示页面映射和访问功能
     */
    vmm_init();

    kprintf("Kernel entered protected mode with paging!\n");
    kprintf("Running in high-half kernel at 0xC0100000+\n");
    kprintf("System ready.\n");
    process_init();
    process_create("idle", idle);
    process_create_user("shell", (void (*)(void))user_entry, 0x301000);
    /* KMALLOC 测试 */
    kmalloc_init();
    void *p1 = kmalloc(32);
    void *p2 = kmalloc(64);
    void *p3 = kmalloc(2048);
    kprintf("kmalloc test: p1=%p, p2=%p, p3=%p\n", p1, p2, p3);
    kfree(p1);
    kfree(p2);
    kfree(p3);
    kprintf("kfree test PASSED!\n");
    /* ATA 硬盘测试 */
    kprintf("MARK_0: before ata_init\n");
    ata_init();
    kprintf("MARK_1: after ata_init\n");
    kprintf("DEBUG: ata_drive_present()=%d\n", ata_drive_present());
      if (ata_drive_present()) {
      uint16_t buf[256]; /* 512 bytes */
      ata_read_sectors(0, 1, buf); /* 读第 0 个扇区 */
      kprintf("ATA Read Sector 0 signature: 0x%x 0x%x\n", buf[0], buf[1]);
    /* 新增：测试 EXT2 */
    ext2_init();

#ifdef EXT2_TEST_FORMAT
    /* 危险：每次启动格式化磁盘（10MB=20480扇区），仅供开发测试；编译加 -DEXT2_TEST_FORMAT 启用 */
    ext2_format(20480);
    ext2_init();

    /* 测试创建文件 */
    vga_printf("Creating file 'hello.txt'...\n");
    ext2_create_file("hello.txt", "Hello VIKI-OS!");

    /* 测试创建目录 */
    vga_printf("Creating directory 'testdir'...\n");
    ext2_create_dir("testdir");
#endif

    ext2_list_root();
    /* 前置 A 测试：读 hello.txt 内容 */
    {
        uint8_t readbuf[64];
        int rlen = ext2_read_file(ext2_get_inode_by_name("hello.txt"), readbuf, 64);
        if (rlen > 0) {
            int ri;
            kprintf("Read %d bytes: ", rlen);
            for (ri = 0; ri < rlen; ri++) vga_putc(readbuf[ri]);
            kprintf("\n");
        } else {
            kprintf("Read failed: %d\n", rlen);
        }
    /* 前置 B+C 测试：解析 hello.elf 并加载到 0x400000 */
    {
        static uint8_t elfbuf[8192];
        uint32_t elfo = ext2_get_inode_by_name("hello.elf");
        if (elfo != 0) {
            int elen = ext2_read_file(elfo, elfbuf, sizeof(elfbuf));
            if (elen > 0) {
                uint32_t entry = 0;
                int rc;
                kprintf("Read ELF: %d bytes (inode %u)\n", elen, elfo);
                elf_dump(elfbuf, (uint32_t)elen);
                rc = elf_load(elfbuf, (uint32_t)elen, &entry);
                if (rc == 0) {
                    kprintf("Loaded at 0x%x, bytes: 0x%x 0x%x 0x%x 0x%x\n",
                            entry,
                            *(uint8_t *)(entry + 0),
                            *(uint8_t *)(entry + 1),
                            *(uint8_t *)(entry + 2),
                            *(uint8_t *)(entry + 3));
                    /* 给 hello 建 2 页用户栈：0x402000-0x403FFF */
                    {
                        void *hello_stack_phys = pmm_alloc_page();
                        void *hello_stack_phys2 = pmm_alloc_page();
                        if (hello_stack_phys && hello_stack_phys2) {
                            vmm_map_page(0x402000, (uint32_t)hello_stack_phys,
                                         PAGE_PRESENT | PAGE_RW | PAGE_USER);
                            vmm_map_page(0x403000, (uint32_t)hello_stack_phys2,
                                         PAGE_PRESENT | PAGE_RW | PAGE_USER);
                            kprintf("hello stack: 0x402000 -> 0x%x, 0x403000 -> 0x%x\n",
                                    (uint32_t)hello_stack_phys, (uint32_t)hello_stack_phys2);
                            process_create_user("hello", (void (*)(void))entry, 0x403FF8);
                            kprintf("hello process created: entry=0x%x esp=0x403FF8\n", entry);
                        } else {
                            kprintf("hello stack alloc failed\n");
                        }
                    }
                } else {
                    kprintf("elf_load failed: %d\n", rc);
                }
            } else {
                kprintf("Read ELF failed: %d\n", elen);
            }
        } else {
            kprintf("No hello.elf on this disk\n");
        }
    }
    }
    }
    /* 最后一刻才开中断，让 Ring3 和调度器跑起来 */
    __asm__ volatile ("sti");

    while (1) { __asm__ volatile ("hlt"); }
}
