#include "../include/klog.h"
#include "../include/port.h"
#include "../include/mmu.h"


static inline uint32_t proc_read_cr3(void) {
    uint32_t v;
    __asm__ volatile("mov %%cr3, %0" : "=r"(v));
    return v;
}
#include "../include/process.h"
#include "../include/pmm.h"
#include "../include/string.h"
#include "../include/tss.h"
#include "../include/vga.h"
#include "../include/vfs.h"

extern uint64_t timer_get_ticks(void);

static process_t *zombie_list = 0;

void process_mark_zombie(void) {
    serial_putc('Z'); serial_putc('=');
    { uint32_t _v = current_process ? current_process->pid : 0xFFFF;
      for (int _s = 28; _s >= 0; _s -= 4)
        serial_putc("0123456789abcdef"[(_v >> _s) & 0xF]); }
    serial_putc('\n');

    if (!current_process) return;

    /* ★ B7: 给 parent 发 SIGCHLD(17) —— 通知子进程死了
     *   sh 在 read 阻塞 → console_read EINTR → syscall_handler 投递 → SIGCHLD handler
     *   ash 的 SIGCHLD handler (如果注册了) 或 SIG_IGN 或 SIG_DFL(ignore) */
    if (current_process->parent) {
        current_process->parent->sig_pending |= (1u << 17);
        klog_printf(&klog_sched, "[sig] SIGCHLD → parent=%u (from child=%u)\n",
                    current_process->parent->pid, current_process->pid);
    }

    current_process->next = zombie_list;
    zombie_list = current_process;
}


static process_t *ready_queue_head = 0;
static process_t *ready_queue_tail = 0;
process_t *current_process = 0;

/* ★ 所有进程链表 —— procfs 用 */
static process_t *all_procs_head = 0;

static void proc_register(process_t *p) {
    if (!p) return;
    p->all_next = all_procs_head;
    all_procs_head = p;
}

static void proc_unregister(process_t *p) {
    process_t **pp = &all_procs_head;
    while (*pp) {
        if (*pp == p) { *pp = p->all_next; return; }
        pp = &(*pp)->all_next;
    }
}

process_t *find_process_by_pid(uint32_t pid) {
    for (process_t *p = all_procs_head; p; p = p->all_next) {
        if (p->pid == pid) return p;
    }



    return 0;
}

/* ================== do_kill — 信号发送 ==================
 *  B3: 只设 sig_pending, 不投递 (B4 timer tick 负责)
 *  pid > 0:  单进程
 *  pid == 0: 广播所有 (简化—无真 pgrp)
 *  pid == -1: 广播除 init (保护 PID 1)
 *  sig == 0: 存在性检查
 */
int do_kill(int pid, int sig) {
    {
        extern process_t *current_process;
        klog_printf(&klog_sched, "[kill] from=%u to=%d sig=%d\n",
                    current_process ? current_process->pid : 0, pid, sig);
    }
    if (sig < 0 || sig >= 32) return -22;

    if (pid > 0) {
        process_t *t = find_process_by_pid((uint32_t)pid);
        if (!t) return -3;
        if (sig > 0) t->sig_pending |= (1u << sig);
        return 0;
    }

    if (pid == 0) {
        /* ★ 简化: pid=0 = "当前进程组" → 只发 current_process 自己
         * ash jc init 的 kill(0, SIGTTOU) 本意是给自己进程组
         * 之前广播给所有进程 → init 也收到 SIGTTOU → wait4 一直 EINTR 循环
         */
        if (current_process && sig > 0)
            current_process->sig_pending |= (1u << sig);
        return 0;
    }

    if (pid == -1) {
        /* 广播所有除 init */
        for (process_t *p = all_procs_head; p; p = p->all_next) {
            if (p->pid == 1) continue;
            if (sig > 0) p->sig_pending |= (1u << sig);
        }
        return 0;
    }

    return -22;
}
static uint32_t next_pid = 1;

static process_t boot_process;   /* 占位，第一次调度前作为 current_process */

void process_init(void) {
    ready_queue_head = 0;
    ready_queue_tail = 0;
    next_pid = 1;

    memset(&boot_process, 0, sizeof(boot_process));
    {
        extern struct vfs_file *vfs_get_console(void);
        struct vfs_file *con = vfs_get_console();
        boot_process.fd_table[0] = con;
        boot_process.fd_table[1] = con;
        boot_process.fd_table[2] = con;
    }
    boot_process.pid = 0;
    boot_process.state = TASK_BLOCKED;
    strcpy(boot_process.name, "boot");
    current_process = &boot_process;
}

process_t *process_create(const char *name, void (*entry)(void)) {
    process_t *proc = (process_t *)pmm_alloc_page();
    if (!proc) return 0;
    memset(proc, 0, sizeof(process_t));
    {
        extern struct vfs_file *vfs_get_console(void);
        struct vfs_file *con = vfs_get_console();
        proc->fd_table[0] = con;
        proc->fd_table[1] = con;
        proc->fd_table[2] = con;
    }
    strcpy(proc->cwd, "/");

    proc->pid = next_pid++;
    proc->start_time = timer_get_ticks();
    proc_register(proc);
    strcpy(proc->name, name);
    proc->state = TASK_READY;
    proc->cr3 = proc_read_cr3();

    uint32_t *stack = (uint32_t *)pmm_alloc_page();
    if (!stack) return 0;
    uint32_t stack_top = (uint32_t)stack + 4096;

    uint32_t *sp = (uint32_t *)stack_top;

    /* 构造中断返回栈（RESTORE_ALL 按此顺序弹出）：
     *   [pt_regs_ptr]   ← addl $4 跳过
     *   edi..eax        ← popa（8 个）
     *   gs,fs,es,ds     ← 4 个
     *   int_no,err_code ← addl $8 跳过
     *   eip,cs,eflags   ← iret
     */
    *(--sp) = 0x202;              /* eflags: IF=1 */
    *(--sp) = 0x08;               /* cs: 内核代码段 */
    *(--sp) = (uint32_t)entry;    /* eip: 入口 */
    *(--sp) = 0;                  /* err_code */
    *(--sp) = 0;                  /* int_no */
    *(--sp) = 0x10;               /* ds */
    *(--sp) = 0x10;               /* es */
    *(--sp) = 0x10;               /* fs */
    *(--sp) = 0x10;               /* gs */
    *(--sp) = 0;                  /* eax */
    *(--sp) = 0;                  /* ecx */
    *(--sp) = 0;                  /* edx */
    *(--sp) = 0;                  /* ebx */
    *(--sp) = 0;                  /* esp (pusha 槽位，忽略) */
    *(--sp) = 0;                  /* ebp */
    *(--sp) = 0;                  /* esi */
    *(--sp) = 0;                  /* edi */
    *(--sp) = 0;                  /* pt_regs_ptr 占位 */

    proc->esp = (uint32_t)sp;

    proc->next = 0;
    if (ready_queue_tail) {
        ready_queue_tail->next = proc;
    } else {
        ready_queue_head = proc;
    }
    ready_queue_tail = proc;

    return proc;
}

void schedule(void) {
    if (!ready_queue_head) return;

    if (current_process && current_process->state == TASK_RUNNING) {
        current_process->state = TASK_READY;
        ready_queue_tail->next = current_process;
        ready_queue_tail = current_process;
        current_process->next = 0;
    }

    /* 跳过 ZOMBIE / DEAD —— fork 子进程 exit 后会被标 ZOMBIE */
    while (ready_queue_head &&
           (ready_queue_head->state == TASK_ZOMBIE ||
            ready_queue_head->state == TASK_DEAD_K)) {
        ready_queue_head = ready_queue_head->next;
        if (!ready_queue_head) ready_queue_tail = 0;
    }
    if (!ready_queue_head) return;

    process_t *next = ready_queue_head;
    ready_queue_head = next->next;
    if (!ready_queue_head) ready_queue_tail = 0;

    next->state = TASK_RUNNING;
    process_t *prev = current_process;
    klog_printf(&klog_sched, "[sched] %s -> %s (next esp=0x%x)\n",
                prev ? prev->name : "(none)", next->name, next->esp);
    {
        uint32_t *fr = (uint32_t *)next->esp;
        klog_printf(&klog_fr, "[fr] eip=0x%x cs=0x%x ef=0x%x uesp=0x%x ss=0x%x\n",
                    fr[15], fr[16], fr[17], fr[18], fr[19]);
    }
    current_process = next;

    {
        uint32_t cur_cr3 = proc_read_cr3();
        if (next->cr3 && next->cr3 != cur_cr3) {
            __asm__ volatile("mov %0, %%cr3" :: "r"(next->cr3));
        }
    }

    /* ★ DIAG: PDE[12] + PTE[0x323] —— 验证 0x3233fac 的映射对不对 */
    {
        uint32_t *_pde = (uint32_t *)PD_VADDR;    /* 高半访问当前 PD */
        uint32_t _pde12 = _pde[12];
        serial_putc('P'); serial_putc('1'); serial_putc('2'); serial_putc('=');
        for (int _sh = 28; _sh >= 0; _sh -= 4)
            serial_putc("0123456789abcdef"[(_pde12 >> _sh) & 0xF]);
        serial_putc(' ');
        if (_pde12 & PAGE_PRESENT) {
            uint32_t *_pt = (uint32_t *)((_pde12 & 0xFFFFF000u) | 0xC0000000u);
            uint32_t _pte = _pt[0x233];
            serial_putc('T'); serial_putc('=');
            for (int _sh = 28; _sh >= 0; _sh -= 4)
                serial_putc("0123456789abcdef"[(_pte >> _sh) & 0xF]);
        } else {
            serial_putc('T'); serial_putc('='); serial_putc('N'); serial_putc('O'); serial_putc('N'); serial_putc('E');
        }
        serial_putc('\n');
    }

    /* ★ DIAG: next->esp 处的 20 dword —— iret 前 CPU 会看到的 frame */
    {
        uint32_t *_p = (uint32_t *)next->esp;
        serial_putc('M'); serial_putc('=');
        if (_p) {
            for (int _i = 0; _i < 20; _i++) {
                uint32_t _v = _p[_i];
                for (int _sh = 28; _sh >= 0; _sh -= 4)
                    serial_putc("0123456789abcdef"[(_v >> _sh) & 0xF]);
                serial_putc(' ');
            }
        }
        serial_putc('\n');
    }

    /* 切到用户进程前，更新 TSS.esp0 指向它的 ring0 内核栈 */
    if (next->kstack_top) {
        tss_set_esp0(next->kstack_top);
    }
    /* ★ per-process TLS —— 切到新进程时重设 GDT[8] 的 base */
    if (next->tls_base) {
        extern void gdt_set_gate_raw(int, uint32_t, uint32_t, uint8_t, uint8_t);
        gdt_set_gate_raw(8, next->tls_base, next->tls_limit, 0xF2, next->tls_gran);
    }
    /* switch_to 已废弃：中断返回路径会从 current_process->esp 恢复 */
}


process_t *process_create_user(const char *name, void (*entry)(void),
                               uint32_t user_stack_top) {
    process_t *proc = (process_t *)pmm_alloc_page();
    if (!proc) return 0;
    memset(proc, 0, sizeof(process_t));
    strcpy(proc->cwd, "/");

    proc->pid = next_pid++;
    proc->start_time = timer_get_ticks();
    proc_register(proc);
    strcpy(proc->name, name);
    proc->state = TASK_READY;
    proc->cr3 = proc_read_cr3();

    /* ring0 内核栈：ring3 -> ring0 时 CPU 从 TSS.esp0 加载 */
    uint32_t *kstack = (uint32_t *)pmm_alloc_page();
    if (!kstack) return 0;
    proc->kstack_top = (uint32_t)kstack + 4096;

    /* 手工构造中断栈，与 SAVE_ALL + iret(5 字段) 布局一致 */
    uint32_t *sp = (uint32_t *)proc->kstack_top;

    *(--sp) = 0x23;               /* ss: 用户数据段 | RPL3 */
    *(--sp) = user_stack_top;     /* useresp */
    *(--sp) = 0x202;              /* eflags: IF=1 */
    *(--sp) = 0x1B;               /* cs: 用户代码段 | RPL3 */
    *(--sp) = (uint32_t)entry;    /* eip */
    *(--sp) = 0;                  /* err_code */
    *(--sp) = 0;                  /* int_no */
    *(--sp) = 0x23;               /* ds */
    *(--sp) = 0x23;               /* es */
    *(--sp) = 0x23;               /* fs */
    *(--sp) = 0x23;               /* gs */
    *(--sp) = 0;                  /* eax */
    *(--sp) = 0;                  /* ecx */
    *(--sp) = 0;                  /* edx */
    *(--sp) = 0;                  /* ebx */
    *(--sp) = 0;                  /* esp (pusha 槽位) */
    *(--sp) = 0;                  /* ebp */
    *(--sp) = 0;                  /* esi */
    *(--sp) = 0;                  /* edi */
    *(--sp) = 0;                  /* pt_regs_ptr 占位 */

    proc->esp = (uint32_t)sp;

    proc->next = 0;
    if (ready_queue_tail) {
        ready_queue_tail->next = proc;
    } else {
        ready_queue_head = proc;
    }
    ready_queue_tail = proc;

    return proc;
}


/* TASK_DEAD_K —— 已回收、不再调度 */
#ifndef TASK_DEAD_K
#define TASK_DEAD_K 4
#endif

/* ================== do_fork ==================
 * deep copy 用户页 → 新 PD；拷 pt_regs 到子 kstack；子 eax=0
 * parent (current_process) 保持原样，return child_pid
 */
static void free_process_memory(process_t *p) {
    if (!p) return;
    proc_unregister(p);
    uint32_t pd_phys = p->cr3;
    if (pd_phys) {
        uint32_t *pd = (uint32_t *)(pd_phys | 0xC0000000u);
        for (uint32_t pde_i = 16; pde_i < 768; pde_i++) {
            uint32_t pde = pd[pde_i];
            if (!(pde & PAGE_PRESENT)) continue;
            uint32_t pt_phys = pde & 0xFFFFF000u;
            uint32_t *pt = (uint32_t *)(pt_phys | 0xC0000000u);
            for (uint32_t pte_i = 0; pte_i < 1024; pte_i++) {
                uint32_t pte = pt[pte_i];
                if (pte & PAGE_PRESENT) {
                    pmm_free_page((void *)(pte & 0xFFFFF000u));
                    pt[pte_i] = 0;
                }
            }
            pmm_free_page((void *)pt_phys);
            pd[pde_i] = 0;
        }
        pmm_free_page((void *)pd_phys);
    }
    if (p->kstack_top) {
        pmm_free_page((void *)(p->kstack_top - PAGE_SIZE));
    }
    pmm_free_page(p);
}

int do_wait4(int target_pid, int *wstatus) {
    process_t **pp = &zombie_list;
    while (*pp) {
        process_t *p = *pp;
        if (p->parent == current_process &&
            (target_pid <= 0 || (uint32_t)target_pid == p->pid)) {
            if (wstatus) *wstatus = (p->exit_code & 0xFF) << 8;
            int pid = (int)p->pid;
            *pp = p->next;
            if (current_process->child_count > 0) current_process->child_count--;
            free_process_memory(p);
            return pid;
        }
        pp = &p->next;
    }
    if (current_process && current_process->child_count > 0) {
        return -4;    /* EINTR — children alive, caller retries */
    }
    return -10;       /* ECHILD — no children at all */
}

int do_fork(struct pt_regs *regs) {
    (void)regs;
    serial_putc('F'); serial_putc('A');
    process_t *parent = current_process;
    if (!parent) { serial_putc('F'); serial_putc('0'); return -1; }

    process_t *child = (process_t *)pmm_alloc_page();
    if (!child) { serial_putc('F'); serial_putc('1'); return -1; }
    memset(child, 0, sizeof(process_t));
    child->pid       = next_pid++;
    child->start_time = timer_get_ticks();
    proc_register(child);
    parent->child_count++;
    child->state     = TASK_READY;
    child->parent    = parent;
    child->exit_code = 0;
    child->tls_base  = parent->tls_base;
    child->tls_limit = parent->tls_limit;
    child->tls_gran  = parent->tls_gran;
    strcpy(child->cwd, parent->cwd);
    child->exe_ino = parent->exe_ino;

    /* ★ 复制 fd_table —— 子进程继承父的 fd（含 console 占位） */
    for (int i = 0; i < VFS_MAX_FD; i++) {
        child->fd_table[i] = parent->fd_table[i];
        if (child->fd_table[i]) child->fd_table[i]->refcount++;
    }
    strcpy(child->name, parent->name);

    /* 1. 新页目录：内核段共享，用户段 deep copy */
    uint32_t parent_pd_phys = proc_read_cr3();
    uint32_t new_pd_phys    = (uint32_t)pmm_alloc_page();
    if (!new_pd_phys) { serial_putc('F'); serial_putc('2'); return -1; }
    memset((void *)new_pd_phys, 0, PAGE_SIZE);

    uint32_t *parent_pd = (uint32_t *)parent_pd_phys;
    uint32_t *new_pd    = (uint32_t *)new_pd_phys;

    /* kernel identity 0..15 (64MB) —— 共享 */
    for (int i = 0; i < 16; i++) new_pd[i] = parent_pd[i];
    /* kernel high-half 768..1022 —— 共享 */
    for (int i = 768; i < 1023; i++) new_pd[i] = parent_pd[i];
    /* PDE[1023] 递归 —— 指向 new_pd 自己 */
    new_pd[1023] = new_pd_phys | PAGE_PRESENT | PAGE_RW | PAGE_USER;

    /* user 16..767 —— deep copy */
    for (int pde_i = 16; pde_i < 768; pde_i++) {
        uint32_t pde = parent_pd[pde_i];
        if (!(pde & PAGE_PRESENT)) continue;

        uint32_t parent_pt_phys = pde & 0xFFFFF000;
        uint32_t *parent_pt = (uint32_t *)parent_pt_phys;

        uint32_t new_pt_phys = (uint32_t)pmm_alloc_page();
        if (!new_pt_phys) { serial_putc('F'); serial_putc('3'); return -1; }
        memset((void *)new_pt_phys, 0, PAGE_SIZE);
        uint32_t *new_pt = (uint32_t *)new_pt_phys;
        new_pd[pde_i] = new_pt_phys | (pde & 0xFFF);

        for (int pte_i = 0; pte_i < 1024; pte_i++) {
            uint32_t pte = parent_pt[pte_i];
            if (!(pte & PAGE_PRESENT)) continue;
            uint32_t old_phys = pte & 0xFFFFF000;
            uint32_t new_phys = (uint32_t)pmm_alloc_page();
            if (!new_phys) { serial_putc('F'); serial_putc('4'); return -1; }
            memcpy((void *)new_phys, (void *)old_phys, PAGE_SIZE);
            new_pt[pte_i] = new_phys | (pte & 0xFFF);
        }
    }

    child->cr3 = new_pd_phys;

    /* 2. kstack + 拷 pt_regs frame */
    uint32_t *ckstack = (uint32_t *)pmm_alloc_page();
    if (!ckstack) { serial_putc('F'); serial_putc('5'); return -1; }
    child->kstack_top = (uint32_t)ckstack + PAGE_SIZE;

    uint32_t frame_start = parent->esp;
    uint32_t frame_end   = parent->kstack_top;
    uint32_t frame_size = 80;   /* ★ 固定 80 字节 = 20 dword iret frame */
    /* ★ 留 4 字节给 ss 槽 —— 帧头有 20 个 dword (0..18 保存的数据 + 19:ss) */
    uint32_t *cp = (uint32_t *)(child->kstack_top - frame_size - 4);
    uint32_t *pp = (uint32_t *)(parent->kstack_top - frame_size);
    for (uint32_t i = 0; i < frame_size / 4; i++) cp[i] = pp[i];
    child->esp = (uint32_t)cp;

    /* 子进程 eax = 0 —— 在 pt_regs 偏移 8 dword 处（见 process_create_user 布局） */
    /* dump child frame — 看 eip/cs/useresp/ss 对不对 */
    serial_putc('C'); serial_putc('=');
    for (int _i = 0; _i < 20; _i++) {
        uint32_t _v = cp[_i];
        for (int _sh = 28; _sh >= 0; _sh -= 4)
            serial_putc("0123456789abcdef"[(_v >> _sh) & 0xF]);
        serial_putc(' ');
    }
    serial_putc('\n');
    /* 也 dump parent->esp */
    serial_putc('P'); serial_putc('e'); serial_putc('=');
    {
        uint32_t _v = parent->esp;
        for (int _sh = 28; _sh >= 0; _sh -= 4)
            serial_putc("0123456789abcdef"[(_v >> _sh) & 0xF]);
    }
    serial_putc(' ');
    serial_putc('K'); serial_putc('t'); serial_putc('=');
    {
        uint32_t _v = parent->kstack_top;
        for (int _sh = 28; _sh >= 0; _sh -= 4)
            serial_putc("0123456789abcdef"[(_v >> _sh) & 0xF]);
    }
    serial_putc('\n');

    cp[8]  = 0;      /* child eax = 0 */
    cp[19] = 0x23;   /* ★ child ss = user data seg | RPL3 */

    /* 3. 入队 */
    child->next = 0;
    if (ready_queue_tail) ready_queue_tail->next = child;
    else ready_queue_head = child;
    ready_queue_tail = child;

    serial_putc('F'); serial_putc('O'); serial_putc('K');
    return (int)child->pid;
}

void process_exit(void) {
    while (1) { __asm__ volatile ("hlt"); }
}

