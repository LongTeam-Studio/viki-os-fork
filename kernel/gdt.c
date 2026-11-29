#include "../include/gdt.h"

/* 强制 8 字节对齐 */
static uint64_t gdt[8];
static struct gdt_ptr gdt_ptr;

/* 设置 8 字节段描述符 */
void gdt_set_gate_raw(int num, uint64_t base, uint32_t limit, uint8_t access, uint8_t granularity) {
    struct gdt_entry *entry = (struct gdt_entry *)&gdt[num];
    entry->limit_low   = (limit & 0xFFFF);
    entry->base_low    = (base & 0xFFFF);
    entry->base_middle = (base >> 16) & 0xFF;
    entry->access      = access;
    entry->granularity = ((limit >> 16) & 0x0F) | (granularity & 0xF0);
    entry->base_high   = (base >> 24) & 0xFF;
}

void gdt_set_tss_gate(uint64_t base, uint32_t limit, uint8_t access, uint8_t gran) {
    gdt_set_gate_raw(GDT_TSS, base, limit, access, gran);
    /* 高 8 字节 (slot 6): 在 64 位下，Base[32:63] 直接放在这 8 字节里 */
    gdt[GDT_TSS + 1] = base >> 32;
}

void gdt_init(void) {
    gdt_ptr.limit = sizeof(gdt) - 1;
    gdt_ptr.base  = (uint64_t)&gdt;

    gdt_set_gate_raw(GDT_NULL, 0, 0, 0, 0);

    /* 
     * 64 位代码段: access 0x9A, flags: G=1, D=0, L=1 (granularity 0xAF)
     * 注意：在 64 位代码段中，D 必须为 0，L 必须为 1。 
     */
    gdt_set_gate_raw(GDT_KERNEL_CODE, 0, 0xFFFFF, 0x9A, 0xAF);

    /* 数据段：access 0x92, flags: G=1, D=1 (granularity 0xCF) */
    gdt_set_gate_raw(GDT_KERNEL_DATA, 0, 0xFFFFF, 0x92, 0xCF);

    /* 用户态代码段: access 0xFA, L=1 (granularity 0xAF) */
    gdt_set_gate_raw(GDT_USER_CODE, 0, 0xFFFFF, 0xFA, 0xAF);

    /* 用户态数据段: access 0xF2 (granularity 0xCF) */
    gdt_set_gate_raw(GDT_USER_DATA, 0, 0xFFFFF, 0xF2, 0xCF);

    /* TSS 描述符预留给 tss_init 来填充 (call gdt_set_tss_gate) */

    /* 加载 GDT */
    gdt_flush(&gdt_ptr);
}
