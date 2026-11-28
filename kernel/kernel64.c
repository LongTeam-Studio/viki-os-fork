#include <stdint.h>
static inline void outb(uint16_t p, uint8_t v) {
    __asm__ volatile ("outb %0, %1" : : "a"(v), "Nd"(p));
}
static inline uint8_t inb(uint16_t p) {
    uint8_t r; __asm__ volatile ("inb %1, %0" : "=a"(r) : "Nd"(p)); return r;
}
static void serial_init(void) {
    outb(0x3F8 + 1, 0x00); outb(0x3F8 + 3, 0x80);
    outb(0x3F8 + 0, 0x03); outb(0x3F8 + 1, 0x00);
    outb(0x3F8 + 3, 0x03); outb(0x3F8 + 2, 0xC7);
    outb(0x3F8 + 4, 0x0B);
}
static void serial_putc(char c) {
    while ((inb(0x3F8 + 5) & 0x20) == 0) { }
    outb(0x3F8, (uint8_t)c);
}
void serial_puts(const char *s) {
    while (*s) serial_putc(*s++);
}

extern void idt64_init(void);
extern void pic_remap(void);
extern void pic_unmask(uint8_t irq);

void kernel64_main(uint32_t magic, uint32_t info_addr) {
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

    idt64_init();
    serial_puts("[IDT] installed\n");
    pic_remap();
    pic_unmask(1);
    __asm__ volatile ("sti");
    serial_puts("[PIC] keyboard enabled\n");
    for (;;) __asm__ volatile ("hlt");
}
