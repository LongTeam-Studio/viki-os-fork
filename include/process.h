#ifndef PROCESS_H
#define PROCESS_H

#include <stdint.h>

#define TASK_RUNNING 0
#define TASK_READY   1
#define TASK_BLOCKED 2
#define TASK_ZOMBIE  3

/* rsp 必须在 offset 8：irq64.S 硬编码了这个偏移 */
typedef struct process {
    uint32_t pid;               /* 0 */
    uint32_t state;             /* 4 */
    uint64_t rsp;               /* 8 —— 保存的 trapframe 栈指针 */
    uint64_t cr3;               /* 16 */
    struct process *next;       /* 24 */
    char name[32];              /* 32 */
    uint64_t kstack_top;        /* 64 —— ring3 用，内核线程置 0 */
} process_t;

void process_init(void);
process_t *process_create(const char *name, void (*entry)(void));
void schedule(void);

extern process_t *current_process;

#endif
