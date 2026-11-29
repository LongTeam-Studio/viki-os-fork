ENTRY(_start_high)
SECTIONS {
    . = 0xC0200000;
    .text : {
        *(.text.start)
        *(.text*)
        *(.ltext*)
    }
    .rodata : { *(.rodata*) *(.lrodata*) }
    .data   : { *(.data*) *(.ldata*) }
    .bss    : {
        _bss_start = .;
        *(.bss*) *(.lbss*) *(COMMON)
        _bss_end = .;
    }
    /* 丢弃内核不需要的段，避免与 text 发生 file offset 重叠 */
    /DISCARD/ : {
        *(.debug*)
        *(.comment)
        *(.note*)
        *(.eh_frame*)
    }
}
