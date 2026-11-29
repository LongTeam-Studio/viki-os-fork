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
}
