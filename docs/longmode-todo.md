# longmode 迁移 TODO

## 已完成
- 64 位 higher-half 架构（0xC0200000，multiboot2）
- 64 位 IDT + 异常打印 rip/cr2
- PIC + IRQ0 (PIT 100Hz) + IRQ1 (键盘 ring buffer)
- port.c / string.c / vga.c / pit.c / keyboard.c / ata.c / ext2.c
- 64 位 GDT（L=1 描述符）+ TSS（rsp0/IST，16 字节门描述符）
- .bss 清零（leaq 避 R_X86_64_32S）
- Makefile64：clang/lld 工具链，Termux 自动走 proot 跑 grub-mkrescue
- CI：.github/workflows/build64.yml

## 进行中
- PMM（物理页帧分配）— 先 port dev 版本，物理地址改 uint64_t
- MMU（4 级页表）— 必须重写：PML4/PDPT/PD/PT，8 字节页表项
- boot_paging 整合 — 当前 boot64h.S 手写 PML4/PDPT，需要和 PMM 协调

## 未开始
- process.c 64 位上下文切换（15 个寄存器 + iretq）
- syscall.c / ring3.S（64 位 syscall 或 int 0x80）
- kmalloc 64 位化（依赖 PMM/MMU）

## 已知遗留债
- vga.c %p 只打印 32 位（已标 warning，切 -mcmodel=kernel 时修）
- -mcmodel=large 是临时方案，未来切 -mcmodel=kernel + VMA 0xFFFFFFFF80200000
- 旧 32 位 boot64.S/wrapper32.S 保留作参考，未来删

## 给下个会话的起手式
1. `git log --oneline -10` 看进度
2. `cat docs/longmode-status.md`（架构+踩坑记录）
3. `cat docs/longmode-todo.md`（本文件）
4. `make -f Makefile64` 验证能构建
5. 继续 TODO 里"进行中"的下一条
