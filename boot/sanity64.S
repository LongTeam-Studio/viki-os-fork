.code64
.section .text
.global asm_iretq_sanity

asm_iretq_sanity:
    pushq $0x10
    movq $0xC0500000, %rax
    pushq %rax
    pushq $0x202
    pushq $0x08
    leaq 1f(%rip), %rax
    pushq %rax
    iretq
1:
    ret
