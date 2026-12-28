/* user/init.c —— 用户态 init (freestanding, no libc) */

static inline int sys_clone_sigchld(void) {
    int r;
    __asm__ volatile("int $0x80"
                     : "=a"(r)
                     : "a"(120), "b"(17), "c"(0)
                     : "memory", "cc");
    return r;
}
static inline int sys_execve(const char *f, char *const *v, char *const *e) {
    int r;
    __asm__ volatile("int $0x80"
                     : "=a"(r)
                     : "a"(11), "b"(f), "c"(v), "d"(e)
                     : "memory", "cc");
    return r;
}
static inline int sys_wait4(int pid, int *st) {
    int r;
    __asm__ volatile("int $0x80"
                     : "=a"(r)
                     : "a"(114), "b"(pid), "c"(st)
                     : "memory", "cc");
    return r;
}
static inline int sys_write(int fd, const char *buf, int len) {
    int r;
    __asm__ volatile("int $0x80"
                     : "=a"(r)
                     : "a"(4), "b"(fd), "c"(buf), "d"(len)
                     : "memory", "cc");
    return r;
}
static inline void sys_exit(int c) {
    __asm__ volatile("int $0x80" :: "a"(252), "b"(c) : "memory", "cc");
    __builtin_unreachable();
}

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }

void __attribute__((used)) init_main(void) {
    const char *msg = "init: PID 1 started\n";
    sys_write(1, msg, slen(msg));

    for (;;) {
        int pid = sys_clone_sigchld();
        if (pid == 0) {
            char *argv[] = {"sh", 0};
            char *envp[] = {"PATH=/bin", 0};
            sys_execve("/bin/sh", argv, envp);
            /* execve 失败 —— 打一条 + 退 */
            const char *ef = "init: execve(/bin/sh) failed\n";
            sys_write(1, ef, slen(ef));
            sys_exit(127);
        }
        int st = 0;
        { int _r; do { _r = sys_wait4(-1, &st); } while (_r == -4); }
        /* ash 退出了 —— 循环重启 */
    }
}

__asm__(
".text\n"
".global _start\n"
".type _start, @function\n"
"_start:\n"
"    xorl %ebp, %ebp\n"
"    call init_main\n"
"1:  hlt\n"
"    jmp 1b\n"
);
