#ifndef SYSCALL_H
#define SYSCALL_H

#include "interrupt.h"

/* 系统调用号 */
#define SYS_exit   1
#define SYS_read   3
#define SYS_write  4
#define SYS_getpid 20
#define SYS_brk     45
#define SYS_ioctl   54
#define SYS_uname   122
#define SYS_set_thread_area 243
#define SYS_ls   500
#define SYS_cat  501

void syscall_init(void);
void syscall_handler(struct pt_regs *regs);

/* 内核态测试：手动构造 pt_regs 调 syscall_handler */
void syscall_selftest(void);

#endif
