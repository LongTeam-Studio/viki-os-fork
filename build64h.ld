ENTRY(_start_high)
SECTIONS {
    . = 0xC0200000;
    .text : {
        *(.text.start)      /* _start_high 最先 */
        *(.text*)
        *(.ltext*)          /* -mcmodel=large 代码 */
    }
    .rodata : {
        *(.rodata*)
        *(.lrodata*)
    }
    .data : {
        *(.data*)
        *(.ldata*)
    }
    .bss : {
        *(.bss*)
        *(.lbss*)
        *(COMMON)
    }
}
