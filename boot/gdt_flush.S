.global gdt_flush
.section .text
.code64

gdt_flush:
    /* %rdi 传参: struct gdt_ptr * */
    lgdt (%rdi)

    /* 重新加载数据段 */
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss

    /* 重新加载 CS (0x08) */
    pushq $0x08
    leaq 1f(%rip), %rax
    pushq %rax
    lretq
1:
    ret
