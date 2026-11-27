/* boot/boot64.S - longmode Phase 1 最小验证 */
.section .bss
.align 4096
pml4:  .skip 4096
pdpt:  .skip 4096
pd:    .skip 4096
.align 16
stack_bottom: .skip 16384
stack_top:

.section .rodata
.align 8
gdt64:
    .quad 0x0000000000000000
    .quad 0x00AF9A000000FFFF
    .quad 0x00CF92000000FFFF
    .quad 0x00CF9A000000FFFF        /* 0x18: 32-bit code, L=0 D=1, flat */
gdt64_end:
gdt_ptr32:
    .word gdt64_end - gdt64 - 1
    .long gdt64
gdt_ptr64:
    .word gdt64_end - gdt64 - 1
    .quad gdt64

.section .text
.global _start
.code32
_start:
    cli
    cld
    mov $stack_top, %esp
    mov %esp, %ebp

    pushfl
    pop %eax
    mov %eax, %ecx
    xor $(1 << 21), %eax
    push %eax
    popfl
    pushfl
    pop %eax
    push %ecx
    popfl
    cmp %ecx, %eax
    je no_long_mode

    mov $0x80000000, %eax
    cpuid
    cmp $0x80000001, %eax
    jb no_long_mode

    mov $0x80000001, %eax
    cpuid
    test $(1 << 29), %edx
    jz no_long_mode

    lea pml4, %edi
    xor %eax, %eax
    mov $(4096/4), %ecx
    rep stosl
    lea pdpt, %edi
    xor %eax, %eax
    mov $(4096/4), %ecx
    rep stosl

    lea pdpt, %eax
    or  $0x3, %eax
    mov %eax, pml4

    lea pd, %eax
    or  $0x3, %eax
    mov %eax, pdpt

    lea pd, %edi
    xor %eax, %eax
    mov $512, %ecx
1:  mov %eax, %edx
    or  $0x83, %edx
    mov %edx, (%edi)          /* 低32位：2MB页物理基址 | 属性 */
    movl $0, 4(%edi)         /* 高32位清零，保证PAE项是完整64位 */
    add $0x200000, %eax
    add $8, %edi             /* PAE页表项 = 8字节 */
    loop 1b

    mov %cr4, %eax
    or  $(1 << 5), %eax
    mov %eax, %cr4

    lea pml4, %eax
    mov %eax, %cr3

    mov $0xC0000080, %ecx
    rdmsr
    or  $(1 << 8), %eax
    wrmsr

    lgdt gdt_ptr32

    lgdt gdt_ptr32

    /* 重载 CS 到 0x18（32 位代码段），否则 CS 仍指向旧 GRUB 缓存 */
    pushl $0x18
    pushl $1f
    lretl
1:
    /* 重载数据段为新 GDT 的 0x10，否则 SS/DS/ES 还指着旧 GRUB 的 0x18，long mode 下非法 */
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov %ax, %fs
    mov %ax, %gs

    /* 探针 P */
    mov $0xE9, %dx
    mov $'P', %al
    out %al, %dx

    mov %cr0, %eax
    or  $0x80000001, %eax
    mov %eax, %cr0
    push %eax
    mov $0xE9, %dx
    mov $'Z', %al
    out %al, %dx
    pop %eax

    /* 探针 R */
    mov $0xE9, %dx
    mov $'R', %al
    out %al, %dx

    /* 用 push+lret 做 32→64 远跳，避开手写 EA 编码的坑 */


    /* 进 64 位：push CS=0x08 + push 目标地址 + lretl */
    pushl $0x08
    pushl $long_mode_entry
    lretl

no_long_mode:
    mov $0xE9, %dx
    mov $'N', %al
    out %al, %dx
2:  hlt
    jmp 2b

.code64
long_mode_entry:
    mov $0xE9, %dx
    mov $'L', %al
    out %al, %dx
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss
    lgdt gdt_ptr64

    mov $stack_top, %rsp
    xor %rbp, %rbp
    call kernel64_main

3:  hlt
    jmp 3b
