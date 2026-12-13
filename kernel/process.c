#include "../include/process.h"
#include "../include/pmm.h"
#include "../include/mmu.h"
#include "../include/string.h"
#include "../include/vga.h"

static process_t *ready_queue_head = 0;
static process_t *ready_queue_tail = 0;
process_t *current_process = 0;
static uint32_t next_pid = 1;

static process_t boot_process;

void process_init(void) {
    ready_queue_head = 0;
    ready_queue_tail = 0;
    next_pid = 1;

    memset(&boot_process, 0, sizeof(boot_process));
    boot_process.pid = 0;
    boot_process.state = TASK_RUNNING;
    strcpy(boot_process.name, "boot");
    current_process = &boot_process;
}

process_t *process_create(const char *name, void (*entry)(void)) {
    uint64_t pcb_pa = pmm_alloc_page();
    if (!pcb_pa) return 0;
    process_t *proc = (process_t *)phys_to_virt(pcb_pa);
    memset(proc, 0, sizeof(process_t));

    proc->pid = next_pid++;
    strcpy(proc->name, name);
    proc->state = TASK_READY;
    proc->cr3 = 0;
    proc->kstack_top = 0;

    uint64_t stack_pa = pmm_alloc_page();
    if (!stack_pa) return 0;
    uint64_t *stack = (uint64_t *)phys_to_virt(stack_pa);
    uint64_t stack_top = (uint64_t)stack + 4096;

    /* 伪造 trapframe（20 quadword = 160 字节），顺序对齐 trapframe_t：
     *   r15,r14,...,rax  ← 15 个 GPR
     *   vector, error    ← 2 个
     *   rip, cs, rflags  ← 3 个
     */
    uint64_t *sp = (uint64_t *)stack_top;
    /* 64 位 iretq 永远弹 5 个值：RIP, CS, RFLAGS, RSP, SS
     * 同 CPL 也一样（SDM Vol 3, 6.14.2）。
     * 之前只 push 3 个，iretq 从 fake frame 之外弹 RSP/SS
     * -> garbage SS -> #GP(0xbf60)。 */
    *(--sp) = 0x10;                             /* SS */
    *(--sp) = (uint64_t)stack_top - 0x200;      /* RSP: thread runtime stack */
    *(--sp) = 0x202;                            /* RFLAGS: IF=1 */
    *(--sp) = 0x08;                             /* CS: kernel code */
    *(--sp) = (uint64_t)entry;                  /* RIP: thread entry */
    *(--sp) = 0;                                /* error_code (irq_common addq $16 skips) */
    *(--sp) = 0;                                /* vector */
    for (int i = 0; i < 15; i++) *(--sp) = 0;   /* 15 GPRs */

    proc->rsp = (uint64_t)sp;

    proc->next = 0;
    if (ready_queue_tail) ready_queue_tail->next = proc;
    else ready_queue_head = proc;
    ready_queue_tail = proc;

    return proc;
}

void schedule(void) {
    if (!ready_queue_head) return;

    /* boot（pid=0）不进队列：进队列就会和测试线程抢 CPU，干扰判断 */
    if (current_process && current_process->state == TASK_RUNNING
        && current_process->pid != 0) {
        current_process->state = TASK_READY;
        ready_queue_tail->next = current_process;
        ready_queue_tail = current_process;
        current_process->next = 0;
    }

    process_t *next = ready_queue_head;
    ready_queue_head = next->next;
    if (!ready_queue_head) ready_queue_tail = 0;

    next->state = TASK_RUNNING;
    current_process = next;

}
