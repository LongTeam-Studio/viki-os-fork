#include "../include/tss.h"
#include "../include/gdt.h"

static struct tss_entry tss;

extern void tss_flush(void);

void tss_init(uint64_t rsp0) {
    /* 不用 <string.h>，手写循环清零 */
    uint8_t *p = (uint8_t *)&tss;
    for (unsigned i = 0; i < sizeof(tss); i++) p[i] = 0;

    tss.rsp0 = rsp0;
    tss.iomap_base = sizeof(tss); /* 没有 I/O 位图 */

    /* TSS 描述符（Type=9 available, Present=1），低 8 字节写 slot 5，高 8 字节写 slot 6 */
    gdt_set_tss_gate((uint64_t)&tss, sizeof(tss) - 1, 0x89, 0x00);

    tss_flush();
}

void tss_set_rsp0(uint64_t rsp0) {
    tss.rsp0 = rsp0;
}
