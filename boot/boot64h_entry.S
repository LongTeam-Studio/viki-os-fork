/* boot/boot64h_entry.S - 64 位入口 */
.section .text.start, "ax"
.code64
.global _start_high

_start_high:
    /* eax = magic, ebx = info，先保存到 callee-saved */
    movl %eax, %r12d
    movl %ebx, %r13d
    movl %ecx, %r14d       /* kernel_phys_end，bss 清零会消耗 %rcx */

    movq $0xC0400000, %rsp   /* 物理 0x400000，在 .bss_end(0xC0227808) 之上，PDPT[3] 1GB 映射区内 */
    xorq %rbp, %rbp

    /* 清零 .bss（objcopy -O binary 不输出，QEMU 物理内存不保证为 0）
     * 用 leaq RIP-relative 而非 movq $sym，避开 R_X86_64_32S 越界 */
    leaq _bss_start(%rip), %rdi
    leaq _bss_end(%rip), %rcx
    subq %rdi, %rcx
    shrq $3, %rcx
    xorq %rax, %rax
    rep stosq

    movl %r12d, %edi
    movl %r13d, %esi
    movl %r14d, %edx       /* 第三个参数：内核物理结束地址 */
    call kernel64_main

_hang64:
    hlt
    jmp _hang64
