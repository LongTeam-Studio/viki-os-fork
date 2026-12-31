#include "../include/klog.h"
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
#include "../include/panic.h"

/* === ELF 大文件读缓冲 vaddr（高半区未映射区）=== */
#define ELFBUF_VADDR   0xE0000000u

/* === 用户栈（32KB，远离所有 ELF 段）=== */
#define USER_STACK_BASE 0x0F000000u
#define USER_STACK_SIZE (32u * 1024u)

static void *alloc_contig_vaddr(uint32_t vaddr, uint32_t size) {
    uint32_t pages = (size + 4095u) / 4096u;
    for (uint32_t i = 0; i < pages; i++) {
        void *phys = pmm_alloc_page();
        if (!phys) {
            kprintf("alloc_contig_vaddr: OOM at page %u of %u\n", i, pages);
            return 0;
        }
        vmm_map_page(vaddr + i * 4096u, (uint32_t)phys, PAGE_PRESENT | PAGE_RW);
    }
    return (void *)vaddr;
}

static uint32_t setup_user_stack(uint32_t entry, uint32_t phdr_vaddr, uint32_t phnum,
                                  const char *argv0, const char *argv1) {
    /* 映射用户栈（32KB at 0x0F000000..0x0F008000） */
    for (uint32_t i = 0; i < USER_STACK_SIZE / 4096u; i++) {
        void *phys = pmm_alloc_page();
        if (!phys) { kprintf("setup_user_stack: OOM\n"); return 0; }
        vmm_map_page(USER_STACK_BASE + i * 4096u, (uint32_t)phys,
                     PAGE_PRESENT | PAGE_RW | PAGE_USER);
    }
    uint32_t esp = USER_STACK_BASE + USER_STACK_SIZE;

    /* 1. 字符串区：[ "busybox\0" ][ "PATH=/bin\0" ] 共 19 字节 */
    uint32_t l0 = 0; while (argv0[l0]) l0++;
    uint32_t l1 = 0; if (argv1) { while (argv1[l1]) l1++; }
    const char *path_s = "PATH=/bin";
    uint32_t lp = 0; while (path_s[lp]) lp++;
    lp += 1;

    uint32_t total = l0 + 1 + (argv1 ? (l1 + 1) : 0) + lp;
    esp -= total;
    esp &= ~3u;
    uint32_t str_base = esp;
    char *dst = (char *)str_base;
    uint32_t off = 0;
    for (uint32_t i = 0; i < l0; i++) dst[off++] = argv0[i];
    dst[off++] = 0;
    uint32_t p_busybox = str_base;

    uint32_t p_sh = 0;
    if (argv1) {
        p_sh = str_base + off;
        for (uint32_t i = 0; i < l1; i++) dst[off++] = argv1[i];
        dst[off++] = 0;
    }

    uint32_t p_path = str_base + off;
    for (uint32_t i = 0; i < lp; i++) dst[off++] = path_s[i];

#define PUSH32(v) (esp -= 4, *(uint32_t *)esp = (uint32_t)(v))

    /* 2. auxv（Linux ABI 必需：glibc 从 envp 结束位置一直扫到 AT_NULL） */
    PUSH32(0);  PUSH32(0);         /* AT_NULL */
    PUSH32(0);  PUSH32(23);        /* AT_SECURE */
    PUSH32(0);  PUSH32(16);        /* AT_HWCAP = 0（无 SSE 等特性） */
    PUSH32(0);  PUSH32(14);        /* AT_EGID */
    PUSH32(0);  PUSH32(13);        /* AT_GID */
    PUSH32(0);  PUSH32(12);        /* AT_EUID */
    PUSH32(0);  PUSH32(11);        /* AT_UID */
    PUSH32(entry);      PUSH32(9); /* AT_ENTRY */
    PUSH32(phnum);      PUSH32(5); /* AT_PHNUM */
    PUSH32(32);         PUSH32(4); /* AT_PHENT */
    PUSH32(phdr_vaddr); PUSH32(3); /* AT_PHDR */
    PUSH32(4096);       PUSH32(6); /* AT_PAGESZ */

    /* 3. envp: [ p_path, NULL ] */
    PUSH32(0);
    PUSH32(p_path);

    /* 4. argv: [p_busybox, (p_sh?), NULL] */
    PUSH32(0);
    if (argv1) PUSH32(p_sh);
    PUSH32(p_busybox);

    /* 5. argc */
    PUSH32(argv1 ? 2 : 1);

#undef PUSH32
    return esp;
}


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

/* 开启 SSE —— busybox/glibc 的 IFUNC 选了 SSE2 版 memcpy，
 * 不设 CR4.OSFXSR=1 就 #UD。内核自身用 -mno-sse 编译，动不到 XMM。 */
static void enable_sse(void) {
    uint32_t cr0, cr4;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1u << 2);   /* clear EM — FPU 模拟关闭 */
    cr0 |=  (1u << 1);   /* set   MP — 监控 coprocessor */
    cr0 &= ~(1u << 3);   /* clear TS — 不因任务切换 trap */
    __asm__ volatile("mov %0, %%cr0" :: "r"(cr0));

    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1u << 9);    /* OSFXSR — 允许 SSE + FXSAVE/FXRSTOR */
    cr4 |= (1u << 10);   /* OSXMMEXCPT — SIMD 浮点异常 */
    __asm__ volatile("mov %0, %%cr4" :: "r"(cr4));
    __asm__ volatile("fninit");   /* 干净初始化 x87 状态 */
}

void kernel_main(unsigned int magic, unsigned int addr) {
    klog_init();   /* 环形 log buffer 初始化 */

    enable_sse();   /* CR4.OSFXSR=1 — glibc SSE2 memcpy 需要 */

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
    /* ★ SysV Init: idle 挪到 init 之后 — 让 init 拿 PID 1 (busybox init 检查 getpid()==1) */
    /* shell disabled for interactive ash test */
    /* process_create_user("shell", (void (*)(void))user_entry, 0x301000); */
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
    ata_init();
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
        uint32_t _ti = ext2_get_inode_by_name("test.txt");
        int rlen = ext2_read_file(_ti, readbuf, 64);
        if (rlen > 0) {
            int ri;
            kprintf("Read %d bytes: ", rlen);
            for (ri = 0; ri < rlen; ri++) vga_putc(readbuf[ri]);
            kprintf("\n");
        } else {
            kprintf("Read failed: %d\n", rlen);
        }
    /* === 加载 init —— Linux fallback 序列 === */
    {
        const char *cands[] = {"/sbin/init", "/etc/init", "/bin/init", "/bin/sh", 0};
        uint32_t ino = 0;
        const char *chosen = 0;
        for (int ci = 0; cands[ci]; ci++) {
            uint32_t x = ext2_lookup_path(cands[ci]);
            if (x) { ino = x; chosen = cands[ci]; break; }
        }
        if (!ino) {
            kprintf("init: no init / sh on disk\n");
        } else {
            kprintf("init: running %s (inode %u)\n", chosen, ino);

            ext2_inode_t inode;
            ext2_read_inode(ino, &inode);
            uint32_t fsize = inode.i_size;
            uint8_t *elfbuf = (uint8_t *)alloc_contig_vaddr(ELFBUF_VADDR, fsize);
            if (!elfbuf) {
                kprintf("init: alloc failed\n");
            } else {
                int elen = ext2_read_file(ino, elfbuf, fsize);
                if (elen > 0) {
                    uint32_t entry = 0;
                    elf_dump(elfbuf, (uint32_t)elen);
                    int rc = elf_load(elfbuf, (uint32_t)elen, &entry);
                    if (rc == 0) {
                        uint32_t e_phoff = *(uint32_t *)(elfbuf + 0x1c);
                        uint16_t e_phnum = *(uint16_t *)(elfbuf + 0x2c);

                        /* phdr vaddr —— PT_PHDR 优先，否则从第一 PT_LOAD 推 */
                        uint32_t phdr_vaddr = 0;
                        for (int pi = 0; pi < e_phnum; pi++) {
                            uint32_t *ph = (uint32_t *)(elfbuf + e_phoff + pi * 32);
                            if (ph[0] == 6) { phdr_vaddr = ph[2]; break; }
                        }
                        if (!phdr_vaddr) {
                            for (int pi = 0; pi < e_phnum; pi++) {
                                uint32_t *ph = (uint32_t *)(elfbuf + e_phoff + pi * 32);
                                if (ph[0] == 1) {
                                    phdr_vaddr = ph[2] + (e_phoff - ph[1]);
                                    break;
                                }
                            }
                        }

                        /* busybox 需要 "busybox sh" 两参数；init 自己只有 "init" */
                        const char *a0 = "init";
                        const char *a1 = 0;
                        if (chosen[0]=='/' && chosen[1]=='b' && chosen[2]=='i' &&
                            chosen[3]=='n' && chosen[4]=='/' && chosen[5]=='s' &&
                            chosen[6]=='h' && chosen[7]==0) {
                            a0 = "busybox"; a1 = "sh";
                        }

                        uint32_t esp = setup_user_stack(entry, phdr_vaddr, e_phnum, a0, a1);
                        if (esp) {
                            process_create_user("init", (void (*)(void))entry, esp);
                            kprintf("init: PID created (entry=0x%x esp=0x%x)\n", entry, esp);
                            /* ★ SysV Init: idle 最后创建 — init 拿 PID 1, idle 拿最高 pid */
                            process_create("idle", idle);
                        } else {
                            kprintf("init: stack failed\n");
                        }
                    } else {
                        kprintf("init: elf_load failed: %d\n", rc);
                    }
                }
            }
        }
    }
    }
    }
    /* 最后一刻才开中断，让 Ring3 和调度器跑起来 */
    __asm__ volatile ("sti");

    while (1) { __asm__ volatile ("hlt"); }
}
