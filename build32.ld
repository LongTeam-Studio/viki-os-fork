ENTRY(_start)
SECTIONS {
    . = 1M;
    .multiboot : { *(.multiboot) }
    .text      : { *(.text*) }
    .rodata    : { *(.rodata*) }
    .data      : { *(.data*) }
    .bss       : { *(.bss*) *(COMMON) }
    . = 0x200000;
    .kernel64  : {
        *(.kernel64)
        . += 0x20000;   /* 预留 128KB 给 64 位 .bss（页表+栈） */
    }
}
