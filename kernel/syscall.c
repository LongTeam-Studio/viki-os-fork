#include "../include/syscall.h"
#include "../include/vga.h"
#include "../include/interrupt.h"
#include "../include/keyboard.h"
#include "../include/ext2.h"

#include "../include/mmu.h"
#include "../include/pmm.h"
#include "../include/string.h"

/* 用户堆 break（brk syscall 使用的当前值） */
static uint32_t user_brk = 0x10000000;
/*
 * 系统调用分发
 * 参数约定（Linux i386 风格）：
 *   eax = syscall 号
 *   ebx, ecx, edx, esi, edi, ebp = 参数 1..6
 * 返回值放回 eax
 */
void syscall_handler(struct pt_regs *regs) {
    uint32_t nr = regs->eax;

    switch (nr) {
        case SYS_write: {
            /* write(fd, buf, len) —— 只支持 fd=1 走 VGA */
            uint32_t fd  = regs->ebx;
            const char *buf = (const char *)regs->ecx;
            uint32_t len = regs->edx;
            (void)fd;  /* 第一版忽略 fd */
            for (uint32_t i = 0; i < len; i++) {
                vga_putc(buf[i]);
            }
            regs->eax = len;
            break;
        }
        //case SYS_exit:
            //vga_printf("[syscall] exit(%u)\n", regs->ebx);
            /* ring3 还没跳，先死循环 */
            //while (1) { __asm__ volatile ("hlt"); }
            //break;
        case SYS_exit:
            vga_printf("[syscall] exit(%u)\n", regs->ebx);
            vga_puts("System halted.\n");
            while (1) { __asm__ volatile ("hlt"); }
            break;
        case 3: {   /* SYS_read */
            int c = keyboard_getchar();
            if (c < 0) {
            regs->eax = 0;
            break;
            }
            *(char *)regs->ecx = (char)c;
            regs->eax = 1;
            break;
            }
        case SYS_brk: {
            uint32_t req = regs->ebx;
            if (req == 0 || req <= user_brk) {
                regs->eax = user_brk;
                break;
            }
            uint32_t vstart = (user_brk + 0xFFF) & ~0xFFFu;
            uint32_t vend   = (req + 0xFFF) & ~0xFFFu;
            uint32_t mapped = user_brk;
            for (uint32_t p = vstart; p < vend; p += PAGE_SIZE) {
                void *phys = pmm_alloc_page();
                if (!phys) {
                    vga_printf("[brk] OOM at 0x%x\n", p);
                    break;
                }
                vmm_map_page(p, (uint32_t)phys, PAGE_PRESENT | PAGE_RW | PAGE_USER);
                for (int j = 0; j < PAGE_SIZE; j++) {
                    *(uint8_t *)(p + j) = 0;
                }
                mapped = p + PAGE_SIZE;
            }
            user_brk = mapped;
            regs->eax = user_brk;
            break;
        }
        case SYS_ioctl: {
            uint32_t req = regs->ecx;
            if (req == 0x5413) {   /* TIOCGWINSZ */
                struct { uint16_t row, col, xpix, ypix; } *ws = (void *)regs->edx;
                if (!ws) { regs->eax = (uint32_t)-14; break; }
                ws->row = 25; ws->col = 80; ws->xpix = 0; ws->ypix = 0;
                regs->eax = 0;
            } else {
                regs->eax = (uint32_t)-25;   /* ENOTTY */
            }
            break;
        }
        case SYS_uname: {
            struct { char sysname[65]; char nodename[65]; char release[65]; char version[65]; char machine[65]; char domainname[65]; } *u = (void *)regs->ebx;
            if (!u) { regs->eax = (uint32_t)-14; break; }
            strcpy(u->sysname,   "Linux");
            strcpy(u->nodename,  "viki");
            strcpy(u->release,   "0.1");
            strcpy(u->version,   "#1");
            strcpy(u->machine,   "i686");
            strcpy(u->domainname, "(none)");
            regs->eax = 0;
            break;
        }
        case SYS_getpid:
            regs->eax = 1;
            break;
        case SYS_ls:
           ext2_list_root();  /* 直接调用咱们刚才写好的打印目录函数 */
           regs->eax = 0;
           break;

        case SYS_cat:
        /* 暂时留空，下一波再写读文件逻辑 */
        regs->eax = 0;
        break;

        default:
            vga_printf("[syscall] unknown nr=%u\n", nr);
            regs->eax = (uint32_t)-1;
            break;
    }
}

void syscall_init(void) {
    /* IDT 门已在 interrupt_init 里设过，这里只做日志 */
    vga_puts("Syscall subsystem initialized (int 0x80).\n");
}

/*
 * 内核态自测：直接构造 pt_regs 调 handler，不真发 int 0x80。
 * 验证分发逻辑，不用切 ring3。
 */
void syscall_selftest(void) {
    struct pt_regs r;
    /* 清零 */
    uint8_t *p = (uint8_t *)&r;
    for (unsigned i = 0; i < sizeof(r); i++) p[i] = 0;

    const char msg[] = "[selftest] hello via syscall_write\n";
    r.eax = SYS_write;
    r.ebx = 1;
    r.ecx = (uint32_t)msg;
    r.edx = sizeof(msg) - 1;

    syscall_handler(&r);
    vga_printf("[selftest] write returned %u\n", r.eax);
}
