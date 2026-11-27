# longmode 分支状态（fork 维护者注）

> 本文件由 fork 维护者添加，不属于上游 README。上游 README 的规则与理念保持不变。

## 分支

| 分支 | 状态 | 说明 |
|------|------|------|
| `dev` | 主线 | i386 32 位，可启动、能跑 ext2 测试 |
| `longmode` | 迁移中 | x86_64 Phase 1 完成：进 long mode + 64 位 C 打串口，未合回 dev |

## Phase 1 踩过的坑（备忘）

1. `.byte 0xEA` 手写远跳被汇编器编成 `00 00` → 用 `push CS / push offset / lret`
2. AT&T `jmp 0x200000` 是相对跳转，多跳 2 字节 → 用 `jmp *%eax`
3. GDT 缺 32 位代码段、开分页前没重载 CS → 加 `0x18` 项 + `push $0x18; push 1f; lretl`
4. **PAE 页表项是 8 字节，PD 写入误用 4 字节步长** → 512 项错位重叠，`mov %cr0` 置 PG 瞬间 #PF；`CR2=0x80000011` 是异常路径崩溃的 QEMU 残象，不是真实缺页地址
