#include "../include/process.h"
#include "../include/kmalloc.h"
#include "../include/mmu.h"
#include "../include/pmm.h"
#include "../include/tss.h"
#include "../include/gdt.h"
#include "../include/ext2.h"
#include "../include/ata.h"
#include "../include/keyboard.h"
#include "../include/pit.h"
#include "../include/port.h"
#include <stdint.h>
void serial_puts(const char *s) {
    while (*s) serial_putc(*s++);
}

extern void idt64_init(void);
extern void pic_remap(void);
extern void pic_unmask(uint8_t irq);

/* ---- 调度测试线程 ---- */
static void thread_a(void) {
    for (;;) {
        serial_puts("A");
        for (volatile int i = 0; i < 5000000; i++);
    }
}

static void thread_b(void) {
    for (;;) {
        serial_puts("B");
        for (volatile int i = 0; i < 5000000; i++);
    }
}

/* ---- iretq 最小测试 ---- */
void kernel64_main(uint32_t magic, uint32_t info_addr, uint32_t kernel_phys_end) {
        serial_init();
    serial_puts("LONG MODE OK\n");
    serial_puts("VIKI-OS: x86_64 higher-half alive\n");
    /* 打印 magic 确认参数传递正确 */
    char buf[20];
    buf[0]='m'; buf[1]='a'; buf[2]='g'; buf[3]='='; buf[4]='0'; buf[5]='x';
    for (int i = 0; i < 8; i++) {
        int d = (magic >> ((7-i)*4)) & 0xF;
        buf[6+i] = d < 10 ? '0'+d : 'a'+d-10;
    }
    buf[14] = '\n'; buf[15] = 0;
    serial_puts(buf);


    /* _kernel_phys_end 来自 build32h.ld，只覆盖 .kernel64（不含 .bss）。
     * 64 位 BSS 物理地址在 0xC0227xxx → 0x227xxx，高于 0x224148，
     * 必须用 _bss_end 的物理地址才是真实上界，否则 PMM 会分配 BSS 页。 */
    {
        extern char _bss_end[];
        uint64_t bss_phys = virt_to_phys_kernel((uint64_t)_bss_end);
        if (bss_phys > kernel_phys_end) kernel_phys_end = (uint32_t)bss_phys;
    }
    pmm_init(info_addr, kernel_phys_end);
    serial_puts("[PMM] initialized\n");
    pmm_dump_stats();


    gdt_init();
    tss_init(0xC0220000); /* 暂时复用当前栈顶，后续进程接管后换成专用内核栈 */
    serial_puts("[GDT/TSS] initialized\n");

    idt64_init();
    serial_puts("[IDT] installed\n");
    keyboard_init();
    pic_remap();
    serial_puts("[PIC] remapped to 0x20-0x2F\n");

    pit_init(100);
    serial_puts("[PIT] 100Hz timer started\n");

    pic_unmask(0);
    pic_unmask(1);
    /* 启用 CR4.OSFXSR (bit 9) + OSXMMEXCPT (bit 10)。
     * Linux 内核 boot 早期必设这两位，属于 x86-64 标准初始化，
     * 与 QEMU TCG 的 IRETQ 行为兼容。 */
    __asm__ volatile (
        "movq %%cr4, %%rax\n"
        "orq $0x600, %%rax\n"
        "movq %%rax, %%cr4\n"
        ::: "rax"
    );
    __asm__ volatile ("sti");
    serial_puts("[PIC] IRQ0 (PIT) + IRQ1 (keyboard) enabled\n");

    extern void vga_init(void);
    extern void vga_puts(const char *s);
    extern int vga_printf(const char *fmt, ...);

    vga_init();
    vga_puts("[VGA] text mode active\n");
    vga_printf("[VGA] d=%d x=0x%x s=%s p=%p\n",
               42, 0xdeadbeef, "hello", (void*)0xC0200000);

    /* ATA + ext2 测试 */
    ata_init();
    if (ata_drive_present()) {
        serial_puts("[ATA] drive present\n");
        serial_puts("[EXT2] format 20480 sectors (DESTRUCTIVE)\n");
        ext2_format(20480);
        if (ext2_init() == 0) {
            serial_puts("[EXT2] mounted\n");
            ext2_list_root();
        } else {
            serial_puts("[EXT2] mount failed\n");
        }
    } else {
        serial_puts("[ATA] no drive (use -hda disk.img)\n");
    }

    /* SCHEDULER: 所有初始化完成（含 sti），创建线程进入调度 */
    process_init();
    process_create("A", thread_a);
    process_create("B", thread_b);
    serial_puts("[SCHED] created threads A and B\n");

    uint64_t last_sec = 0;
    for (;;) {
        uint64_t now_sec = timer_get_ticks() / 100;
        if (now_sec != last_sec) {
            last_sec = now_sec;
            vga_printf("[PIT] %u sec, ticks=%u\n",
                       (unsigned)now_sec, (unsigned)timer_get_ticks());
        }
        int ch = keyboard_getchar();
        if (ch >= 0) {
            vga_printf("[KBD] '%c' (0x%x)\n", ch, (unsigned)ch);
        }
        __asm__ volatile ("hlt");
    }
}
