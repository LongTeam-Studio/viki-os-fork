.macro IRQ num, stub
irq\num:
    pushq $0
    pushq $\stub
    jmp irq_common
.endm

IRQ 0,  32
IRQ 1,  33
IRQ 2,  34
IRQ 3,  35
IRQ 4,  36
IRQ 5,  37
IRQ 6,  38
IRQ 7,  39
IRQ 8,  40
IRQ 9,  41
IRQ 10, 42
IRQ 11, 43
IRQ 12, 44
IRQ 13, 45
IRQ 14, 46
IRQ 15, 47

irq_common:
    pushq %rax
    pushq %rbx
    pushq %rcx
    pushq %rdx
    pushq %rsi
    pushq %rdi
    pushq %rbp
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15

    /* 保存当前 rsp 到 current_process->rsp（offset 8） */
    movq current_process(%rip), %rax
    testq %rax, %rax
    jz 1f
    movq %rsp, 8(%rax)
1:
    movq %rsp, %rdi
    call irq_dispatch

    /* 从 current_process->rsp 载入（schedule 可能已切换进程） */
    movq current_process(%rip), %rax
    testq %rax, %rax
    jz 2f
    movq 8(%rax), %rsp
2:
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rbp
    popq %rdi
    popq %rsi
    popq %rdx
    popq %rcx
    popq %rbx
    popq %rax
    addq $16, %rsp
    /* 清 RFLAGS.bit16 (RF)：QEMU TCG 在 sti 后立即注入中断时会置 RF，
     * IRETQ 弹 RF=1 的 RFLAGS 抛 #GP(0)。真机无此问题但清掉无害。
     * 只清 RF，保留原始 RFLAGS 其他位（IF/DF 等）。 */
    andq $-65537, 16(%rsp)
    .byte 0x48, 0xcf

.section .rodata
.global irq_stub_table
irq_stub_table:
    .quad irq0,  irq1,  irq2,  irq3,  irq4,  irq5,  irq6,  irq7
    .quad irq8,  irq9,  irq10, irq11, irq12, irq13, irq14, irq15
