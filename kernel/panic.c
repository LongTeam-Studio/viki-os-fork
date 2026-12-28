#include "../include/panic.h"
#include "../include/string.h"
#include "../include/process.h"
#include <stdarg.h>

/* 前置声明 —— 避免 include 依赖 */
extern void vga_putc(char c);
extern void serial_putc(char c);

/* 符号表 —— 由 tools/gen_syms.py 生成 */
struct ksym { uint32_t addr; uint32_t size; const char *name; };
extern struct ksym _ksymtab[];
extern int _ksymtab_count;

/* ---- 输出 helpers ---- */
static void p_putc(char c) {
    /* vga_putc 内部已 mirror serial —— 只调它一个 */
    vga_putc(c);
}
static void p_puts(const char *s) {
    while (*s) p_putc(*s++);
}
static void p_printf(const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    p_puts(buf);
}

/* ---- 符号查找 ---- */

static int looks_like_return_addr(uint32_t addr) {
    if (addr < 5) return 0;
    const uint8_t *p = (const uint8_t *)(addr - 5);
    if (p[0] == 0xE8) return 1;          /* call rel32 */
    if (addr >= 2) {
        const uint8_t *q = (const uint8_t *)(addr - 2);
        if (q[0] == 0xFF && (q[1] & 0x38) == 0x10) return 1;   /* call r/m32 */
    }
    return 0;
}

static const char *sym_lookup(uint32_t addr, uint32_t *off, uint32_t *size) {
    /* 1. 严格区间 */
    for (int i = 0; i < _ksymtab_count; i++) {
        uint32_t a = _ksymtab[i].addr;
        uint32_t s = _ksymtab[i].size;
        if (addr >= a && addr < a + s) {
            if (off) *off = addr - a;
            if (size) *size = s;
            return _ksymtab[i].name;
        }
    }
    /* 2. fallback — 最近更小符号, 0x1000 内 */
    int best = -1;
    uint32_t best_addr = 0;
    for (int i = 0; i < _ksymtab_count; i++) {
        uint32_t a = _ksymtab[i].addr;
        if (a <= addr && a > best_addr) {
            best_addr = a;
            best = i;
        }
    }
    if (best >= 0 && (addr - _ksymtab[best].addr) < 0x1000) {
        if (off) *off = addr - _ksymtab[best].addr;
        if (size) *size = _ksymtab[best].size;
        return _ksymtab[best].name;
    }
    return 0;
}
static void sym_print(uint32_t addr) {
    uint32_t off, size;
    const char *name = sym_lookup(addr, &off, &size);
    if (name) p_printf("%s+0x%x/0x%x", name, off, size);
    else      p_printf("0x%x", addr);
}

/* ---- 核心 ---- */
static void __attribute__((noreturn)) do_panic(const char *tag, const char *msg,
                                                uint32_t rip) {
    p_puts("\n");
    p_printf("%s: %s\n", tag, msg);

    int pid = current_process ? (int)current_process->pid : 0;
    const char *comm = (current_process && current_process->name[0])
                     ? current_process->name : "(none)";
    p_printf("CPU:0 PID: %d Comm: %s Not tainted\n", pid, comm);

    p_puts("RIP: 0010:"); sym_print(rip); p_puts("\n");

    p_puts("Call Trace:\n");
    uint32_t esp;
    __asm__ volatile("mov %%esp, %0" : "=r"(esp));
    uint32_t top = (current_process && current_process->kstack_top)
                 ? current_process->kstack_top : (esp + 8192);
    int printed = 0;
    uint32_t last_hit = 0;
    for (uint32_t *p = (uint32_t *)esp;
         (uint32_t)p < top && printed < 16; p++) {
        uint32_t v = *p;
        if (v == last_hit) continue;      /* ★ dedup 相邻重复 */
        uint32_t off, size;
        if (sym_lookup(v, &off, &size) && looks_like_return_addr(v)) {
            p_puts("  "); sym_print(v); p_puts("\n");
            last_hit = v;
            printed++;
        }
    }

    p_printf("---[ end %s: %s ]---\n", tag, msg);

    for (;;) __asm__ volatile("cli; hlt");
}

void panic(const char *fmt, ...) {
    __asm__ volatile("cli");
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    uint32_t rip = (uint32_t)(uintptr_t)__builtin_return_address(0);
    do_panic("Kernel panic - not syncing", msg, rip);
}

void oops(const char *fmt, ...) {
    __asm__ volatile("cli");
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    uint32_t rip = (uint32_t)(uintptr_t)__builtin_return_address(0);
    do_panic("Oops", msg, rip);
}

void warn(const char *fmt, ...) {
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    p_printf("WARNING: %s\n", msg);
}
