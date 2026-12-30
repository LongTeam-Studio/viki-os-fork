// include/process.h
#ifndef PROCESS_H
#define PROCESS_H

#include <stdint.h>

#define TASK_RUNNING 0
#define TASK_READY   1
#define TASK_BLOCKED 2
#define TASK_ZOMBIE  3
#define TASK_DEAD_K  4

struct vfs_file;

typedef struct process {
    uint32_t pid;                // 进程ID
    uint32_t state;              // 进程状态
    uint32_t esp;                // 保存的栈指针 (上下文切换的关键)
    uint32_t cr3;                // 页目录物理地址
    struct process *next;        // 链表指针
    char name[32];
    uint32_t kstack_top;         // ring0 内核栈顶
    struct vfs_file *fd_table[32];   /* VFS fd table */
    int       exit_code;         /* exit / exit_group 的退出码 */
    struct process *parent;      /* 父进程，wait4 用 */
    uint32_t tls_base;           /* ★ per-process TLS base */
    uint32_t tls_limit;          /* ★ TLS GDT limit */
    uint32_t tls_gran;           /* ★ TLS GDT gran byte */
    int child_count;             /* ★ number of children (live+zombie) for wait4 */
    char cwd[64];                /* ★ per-process cwd */
    uint32_t exe_ino;            /* ★ 当前 PD 里加载的 ELF inode */
    struct process *all_next;   /* ★ 所有进程链表 */
    uint64_t start_time;         /* ★ PIT tick, 进程创建时刻 */

    /* ───── 信号系统 (B phase) ───── */
    uint32_t sig_pending;        /* 待处理信号 bitmap: bit(nr) = pending */
    uint32_t sig_mask;           /* 屏蔽位 bitmap */
    uint32_t sig_handlers[32];   /* 每个 sig 的 handler; 0=SIG_DFL, 1=SIG_IGN */
    uint32_t sig_flags[32];      /* SA_* flags (SA_RESTART/SA_SIGINFO/...) */
    uint32_t sig_restorer[32];   /* sa_restorer（trampoline 地址） */
} process_t;

void process_init(void);
process_t *process_create(const char *name, void (*entry)(void));
process_t *process_create_user(const char *name, void (*entry)(void), uint32_t user_stack_top);
void schedule(void);
void switch_to(process_t *prev, process_t *next);
void process_exit(void);

extern process_t *current_process;
process_t *find_process_by_pid(uint32_t pid);

struct pt_regs;
int do_fork(struct pt_regs *regs);
int do_kill(int pid, int sig);
int do_wait4(int target_pid, int *wstatus);
void process_mark_zombie(void);

#endif
