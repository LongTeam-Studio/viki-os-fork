/* boot/boot64h_entry.S - 64 位入口，在 .kernel64 段开头（VMA 0xC0200000） */
.section .text.start, "ax"
.code64
.global _start_high
_start_high:
    /* eax = magic, ebx = info（32 位 lret 保留） */
    movq $0xC0220000, %rsp    /* 64 位栈，在 .kernel64 段末尾 */
    xorq %rbp, %rbp

    movl %eax, %edi           /* 第一个参数：magic */
    movl %ebx, %esi           /* 第二个参数：info 物理地址 */
    call kernel64_main

_hang64:
    hlt
    jmp _hang64
