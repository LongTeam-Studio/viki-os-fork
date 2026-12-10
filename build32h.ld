ENTRY(_start)
SECTIONS {
    . = 1M;
    .boot : {
        *(.multiboot)
        *(.boot)
        . = ALIGN(4096);
        *(.boot.bss)
        *(.boot.data)
    }
    /* 64 位 payload: LMA 0x200000，VMA 0xC0200000 */
    . = 0xC0200000;
    .kernel64 : AT(0x200000) {
        *(.kernel64)
        . += 0x20000;
    }
    _kernel_phys_end = 0x200000 + SIZEOF(.kernel64);
}
