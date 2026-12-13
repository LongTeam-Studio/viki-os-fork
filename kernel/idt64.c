#include <stdint.h>

typedef struct __attribute__((packed)) {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t  ist;
    uint8_t  type_attr;
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t reserved;
} idt_entry_t;

typedef struct __attribute__((packed)) {
    uint16_t limit;
    uint64_t base;
} idtr_t;

static idt_entry_t idt[256];
extern uint64_t isr_stub_table[];
extern uint64_t irq_stub_table[];

extern void serial_puts(const char *s);
extern void pic_eoi(uint8_t irq);
extern void keyboard_irq(void);

static void put_hex(uint64_t v) {
    char buf[19]; buf[0]='0'; buf[1]='x';
    for (int i = 0; i < 16; i++) {
        int d = (v >> ((15-i)*4)) & 0xF;
        buf[2+i] = d < 10 ? '0'+d : 'a'+d-10;
    }
    buf[18] = 0;
    serial_puts(buf);
}

static const char *exc_name[22] = {
    "#DE","#DB","#NMI","#BP","#OF","#BR","#UD","#NM",
    "#DF","","#TS","#NP","#SS","#GP","#PF","","#MF",
    "#AC","#MC","#XM","#VE","#CP"
};

typedef struct {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t vector, error_code;
    uint64_t rip, cs, rflags;
} trapframe_t;

void isr_dispatch(trapframe_t *t) {
    serial_puts("\n[EXC] ");
    serial_puts(exc_name[t->vector]);
    serial_puts(" err=");   put_hex(t->error_code);
    serial_puts(" rip=");   put_hex(t->rip);
    if (t->vector == 14) {
        uint64_t cr2;
        __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));
        serial_puts("  cr2="); put_hex(cr2); serial_puts("\n");
    }
    for (;;) __asm__ volatile ("hlt");
}

extern void timer_handler(void);

extern void schedule(void);

void irq_dispatch(trapframe_t *t) {
    uint8_t irq = (uint8_t)(t->vector - 32);
    if (irq == 0) timer_handler();
    if (irq == 1) keyboard_irq();
    pic_eoi(irq);
    if (irq == 0) schedule();   /* PIT 后调度 */
}

static void idt_set(int vec, uint64_t handler) {
    idt[vec].offset_low  = handler & 0xFFFF;
    idt[vec].selector    = 0x08;
    idt[vec].ist         = 0;
    idt[vec].type_attr   = 0x8E;
    idt[vec].offset_mid  = (handler >> 16) & 0xFFFF;
    idt[vec].offset_high = (handler >> 32) & 0xFFFFFFFF;
    idt[vec].reserved    = 0;
}

void idt64_init(void) {
    for (int i = 0; i < 22; i++) {
        if (i == 9 || i == 15) continue;
        idt_set(i, isr_stub_table[i]);
    }
    for (int i = 0; i < 16; i++) {
        idt_set(0x20 + i, irq_stub_table[i]);
    }
    idtr_t idtr = { sizeof(idt) - 1, (uint64_t)idt };
    __asm__ volatile ("lidt %0" : : "m"(idtr));
}
