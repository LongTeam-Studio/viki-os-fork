/* boot/wrapper32.S - 32 位 ELF 外壳，multiboot 入口跳 0x200000 */
.set MB_MAGIC,    0x1BADB002
.set MB_FLAGS,    0x00000003
.set MB_CHECKSUM, -(MB_MAGIC + MB_FLAGS)

.section .multiboot, "a"
.align 4
.long MB_MAGIC
.long MB_FLAGS
.long MB_CHECKSUM

.section .text
.global _start
.code32
_start:
    cli
    /* 绝对间接跳转，避免 AT&T 相对跳转歧义 */
    mov $0x200000, %eax
    jmp *%eax

.section .kernel64, "a"
.align 4096
.incbin "build/kernel64.bin"
