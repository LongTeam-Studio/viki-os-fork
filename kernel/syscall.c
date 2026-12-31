#include "../include/exec.h"
#include "../include/klog.h"
#include "../include/syscall.h"
#include "../include/vga.h"
#include "../include/interrupt.h"
#include "../include/keyboard.h"
#include "../include/ext2.h"

#include "../include/mmu.h"
#include "../include/pmm.h"
#include "../include/string.h"
#include "../include/gdt.h"
#include "../include/vfs.h"
#include "../include/process.h"

/* 用户堆 break（brk syscall 使用的当前值） */
static uint32_t user_brk = 0x10000000;
void set_user_brk(uint32_t v) { user_brk = v; }

/*
 * 系统调用分发
 * 参数约定（Linux i386 风格）：
 *   eax = syscall 号
 *   ebx, ecx, edx, esi, edi, ebp = 参数 1..6
 * 返回值放回 eax
 */
/* ★ 给 unlink/unlinkat 用的路径拆解 —— 抽自 case 295 逻辑 */
static int _resolve_parent_name(const char *path,
                                 uint32_t *parent_ino_out,
                                 char *name_out, int name_max) {
    char absp[256];
    int i;

    if (!path || !path[0]) return -2;

    /* 相对 → 绝对 */
    if (path[0] != '/') {
        const char *cwd = (current_process && current_process->cwd[0])
                        ? current_process->cwd : "/";
        i = 0;
        while (cwd[i] && i < 200) { absp[i] = cwd[i]; i++; }
        if (i == 0) absp[i++] = '/';
        else if (absp[i-1] != '/') absp[i++] = '/';
        const char *p = path;
        while (*p && i < 255) absp[i++] = *p++;
        absp[i] = 0;
    } else {
        i = 0;
        while (path[i] && i < 255) { absp[i] = path[i]; i++; }
        absp[i] = 0;
    }

    /* 找最后一个 '/' */
    int len = 0;
    while (absp[len]) len++;
    int last_slash = -1;
    for (int j = len - 1; j >= 0; j--) {
        if (absp[j] == '/') { last_slash = j; break; }
    }
    if (last_slash < 0) return -2;

    const char *name_ptr = absp + last_slash + 1;
    if (name_ptr[0] == 0) return -2;   /* 以 / 结尾 → 不是文件 */

    int ni = 0;
    while (name_ptr[ni] && ni < name_max - 1) {
        name_out[ni] = name_ptr[ni];
        ni++;
    }
    name_out[ni] = 0;

    absp[last_slash] = 0;
    if (absp[0] == 0) { absp[0] = '/'; absp[1] = 0; }

    uint32_t pino = vfs_lookup_path(absp);
    if (pino == 0) return -2;
    *parent_ino_out = pino;
    return 0;
}

int g_fg_pgrp = 1;   /* foreground pgrp tracked by TIOCSPGRP — exposed for tty (B6b) */


void syscall_handler(struct pt_regs *regs) {
    uint32_t nr = regs->eax;

    klog_printf(&klog_sc, "[SC] %u\n", nr);
    switch (nr) {
        case 2: {   /* fork() —— 无参数，ebx 是垃圾 —— 不要读它当 flags */
            int pid = do_fork(regs);
            regs->eax = (uint32_t)pid;
            break;
        }
        case 190: {  /* vfork — busybox init 的 fork 路径
                     * [SC] 190 → ENOSYS → "can't fork"
                     * 简化实现: 同 do_fork — 子进程独立页表副本
                     * (真 vfork 是共享父进程空间 + 父进程 suspend —
                     *  但 busybox init 子进程立即 execve，所以 do_fork 语义够用)
                     */
            int pid = do_fork(regs);
            regs->eax = (uint32_t)pid;
            break;
        }
        case 120: { /* clone(flags, stack, ptid, ctid, tls) —— 才读 flags */
            uint32_t flags = regs->ebx;
            uint32_t stack = regs->ecx;
            if ((flags & 0xFF) != 17 || stack != 0) {
                regs->eax = (uint32_t)-38;   /* 非 fork 的 clone：暂不支持 */
                break;
            }
            int pid = do_fork(regs);
            regs->eax = (uint32_t)pid;
            break;
        }

        case 114: { /* wait4(pid, wstatus, options, rusage) */
            int target = (int)regs->ebx;
            int *ws = (int *)regs->ecx;
            serial_putc('Q'); serial_putc('=');
            int r = do_wait4(target, ws);
            serial_putc('q'); serial_putc('=');
            serial_putc((r < 0) ? '-' : '+');
            { uint32_t _v = (r < 0) ? (uint32_t)(-r) : (uint32_t)r;
              for (int _s = 28; _s >= 0; _s -= 4) serial_putc("0123456789abcdef"[(_v >> _s) & 0xF]); }
            serial_putc('\n');
            if (r < 0 && r != -10) schedule();   /* ★ ECHILD 时不 schedule —— 直接给 ash */
            regs->eax = (uint32_t)r;
            break;
        }



        case 11: {   /* execve(filename, argv, envp) */
            const char *filename = (const char *)regs->ebx;
            char *const *argv = (char *const *)regs->ecx;
            char *const *envp = (char *const *)regs->edx;
            uint32_t eip, esp;
            klog_printf(&klog_exec, "[execve-in] '%s'\n", filename ? filename : "?");
            int r = do_execve(filename, argv, envp, &eip, &esp);
            klog_printf(&klog_exec, "[execve] r=%d\n", r);
            if (r < 0) { regs->eax = (uint32_t)r; break; }
            {
                /* DIAG: 打印 execve 成功后设置的 eip/useresp + 那里字节 */
                serial_putc('X'); serial_putc('=');
                serial_putc('0' + (current_process->pid % 10));
                serial_putc(' ');
                serial_putc('e'); serial_putc('=');
                for (int sh = 28; sh >= 0; sh -= 4)
                    serial_putc("0123456789abcdef"[(eip >> sh) & 0xF]);
                serial_putc(' ');
                serial_putc('u'); serial_putc('=');
                for (int sh = 28; sh >= 0; sh -= 4)
                    serial_putc("0123456789abcdef"[(esp >> sh) & 0xF]);
                serial_putc(' ');
                serial_putc('b'); serial_putc('=');
                {
                    uint32_t _b = *(uint32_t *)eip;
                    for (int sh = 28; sh >= 0; sh -= 4)
                        serial_putc("0123456789abcdef"[(_b >> sh) & 0xF]);
                }
                serial_putc('\n');
            }
            regs->eip = eip;
            regs->useresp = esp;
            regs->eax = 0;
            regs->ebx = 0; regs->ecx = 0; regs->edx = 0;
            regs->esi = 0; regs->edi = 0; regs->ebp = 0;
            regs->gs  = 0;   /* ★ execve 清 TLS —— busybox 自己会 set_thread_area */
            break;
        }

        case 64:   /* getppid */
            regs->eax = (current_process && current_process->parent)
                        ? current_process->parent->pid : 0;
            break;

        case SYS_brk: {
            uint32_t req = regs->ebx;

            /* 诊断 + 上限 */
            serial_putc('b'); serial_putc('=');
            for (int sh = 28; sh >= 0; sh -= 4)
                serial_putc("0123456789abcdef"[(req >> sh) & 0xF]);
            serial_putc(' ');
            /* 拒绝 insane 值 */
            if (req > 0x50000000u) { regs->eax = user_brk; break; }
            if (req > user_brk && (req - user_brk) > 0x1000000u) {
                regs->eax = user_brk; break;   /* 单次 >16MB 拒绝 */
            }
            if (req == 0 || req <= user_brk) {
                regs->eax = user_brk;
                break;
            }
            uint32_t old_brk = user_brk;
            uint32_t new_end = (req + 4095u) & ~4095u;
            uint32_t va = (old_brk + 4095u) & ~4095u;
            int ok = 1;
            for (; va < new_end; va += 4096) {
                void *phys = pmm_alloc_page();
                if (!phys) { ok = 0; break; }
                vmm_map_page(va, (uint32_t)phys, PAGE_PRESENT | PAGE_RW | PAGE_USER);
            }
            if (ok) user_brk = req;
            regs->eax = user_brk;
            break;
        }


        /* ===== VFS L1 后半：ls 全套 ===== */

        case 199:   /* getuid32 */
        case 200:   /* getgid32 */
        case 201:   /* geteuid32 */
        case 202:   /* getegid32 */
            regs->eax = 0;
            break;

        case 220: { /* getdents64(fd, buf, count) */
            int fd = (int)regs->ebx;
            void *buf = (void *)regs->ecx;
            uint32_t count = regs->edx;
            if (fd < VFS_FD_FIRST || fd >= VFS_MAX_FD) { regs->eax = (uint32_t)-9; break; }
            struct vfs_file *f = current_process->fd_table[fd];
            if (!f) { regs->eax = (uint32_t)-9; break; }
            regs->eax = (uint32_t)vfs_getdents64(f, buf, count);
            break;
        }

        case 195: { /* stat64(path, buf) */
            regs->eax = (uint32_t)vfs_stat64_path((const char *)regs->ebx, (void *)regs->ecx);
            break;
        }

        case 196: { /* lstat64(path, buf) — 不做 symlink，同 stat64 */
            regs->eax = (uint32_t)vfs_stat64_path((const char *)regs->ebx, (void *)regs->ecx);
            break;
        }

        case 197: { /* fstat64(fd, buf) */
            int fd = (int)regs->ebx;
            if (fd < VFS_FD_FIRST || fd >= VFS_MAX_FD) { regs->eax = (uint32_t)-9; break; }
            struct vfs_file *f = current_process->fd_table[fd];
            if (!f) { regs->eax = (uint32_t)-9; break; }
            regs->eax = (uint32_t)vfs_stat64_ino(f->ino, (void *)regs->ecx);
            break;
        }

        case 262:   /* newfstatat(dirfd, path, statbuf, flags) */
                case 383: { /* statx(dirfd, path, flags, mask, statxbuf) */
            const char *path = (const char *)regs->ecx;
            void    *sbuf  = (void *)regs->edi;
            if (!sbuf) { regs->eax = (uint32_t)-14; break; }

            struct linux_stat64 st;
            int rc;
            int dirfd = (int)regs->ebx;
            uint32_t sflags = regs->edx;

            /* ★ AT_EMPTY_PATH: path 空 + dirfd 有效 → stat fd 本身
             *   用 vfs_stat64_ino 拿完整 mode/size/nlink —— 别硬编码 st_mode */
            if ((path == 0 || path[0] == 0) && dirfd >= 0 && sflags & 0x1000) {
                extern process_t *current_process;
                if (dirfd >= 0 && dirfd < 64 && current_process->fd_table[dirfd]) {
                    struct vfs_file *_f = current_process->fd_table[dirfd];
                    extern int vfs_stat64_ino(uint32_t, void *);
                    rc = vfs_stat64_ino(_f->ino, &st);
                } else {
                    regs->eax = (uint32_t)-9;
                    break;
                }
            } else if (path && path[0] == '/') {
                rc = vfs_stat64_path(path, &st);
            } else {
                extern process_t *current_process;
                char absp[256];
                const char *cwd = (current_process && current_process->cwd[0])
                                ? current_process->cwd : "/";
                int i = 0;
                while (cwd[i] && i < 200) { absp[i] = cwd[i]; i++; }
                if (i > 0 && absp[i-1] != '/') absp[i++] = '/';
                const char *p = path ? path : "";
                while (*p && i < 255) absp[i++] = *p++;
                absp[i] = 0;
                rc = vfs_stat64_path(absp, &st);
            }
            if (rc < 0) { regs->eax = (uint32_t)rc; break; }

            struct linux_statx *sx = (struct linux_statx *)sbuf;
            memset(sx, 0, sizeof(*sx));
            sx->stx_mask      = 0x7ff;
            sx->stx_blksize   = st.st_blksize;
            sx->stx_nlink     = st.st_nlink;
            sx->stx_uid       = st.st_uid;
            sx->stx_gid       = st.st_gid;
            sx->stx_mode      = (uint16_t)st.st_mode;
            sx->stx_ino       = st.st_ino;
            sx->stx_size      = st.st_size;
            sx->stx_blocks    = st.st_blocks;
            sx->stx_atime.tv_sec = st.st_atime;
            sx->stx_mtime.tv_sec = st.st_mtime;
            sx->stx_ctime.tv_sec = st.st_ctime;
            klog_printf(&klog_vfs,  "[statx] dirfd=%d path='%s' flags=0x%x -> ino=%u size=%u\n", dirfd, path ? path : "(null)", sflags, (uint32_t)st.st_ino, (uint32_t)st.st_size);
            regs->eax = 0;
            break;
        }

case 300: { /* fstatat64 */
            int      dirfd = (int)regs->ebx;
            const char *path = (const char *)regs->ecx;
            void    *sbuf = (void *)regs->edx;
            uint32_t flags = regs->esi;

            if (!sbuf) { regs->eax = (uint32_t)-14; break; }

            /* AT_EMPTY_PATH: 空串 + dirfd 有效 → stat fd 本身 */
            if (!path || path[0] == 0) {
                if (dirfd >= VFS_FD_FIRST && dirfd < VFS_MAX_FD) {
                    struct vfs_file *f = current_process->fd_table[dirfd];
                    if (f) { regs->eax = (uint32_t)vfs_stat64_ino(f->ino, sbuf); break; }
                }
                regs->eax = (uint32_t)-2;
                break;
            }

            if (path[0] == '/' || path[0] == '.') {
                /* 绝对路径 / "." / "./..." —— vfs_lookup_path 会规范化相对路径 */
                regs->eax = (uint32_t)vfs_stat64_path(path, sbuf);
            } else if (dirfd >= VFS_FD_FIRST && dirfd < VFS_MAX_FD) {
                /* 相对 fd —— 暂不支持 */
                regs->eax = (uint32_t)-2;
            } else {
                /* cwd=/" —— 也送 vfs_stat64_path 做规范化 */
                regs->eax = (uint32_t)vfs_stat64_path(path, sbuf);
            }
            break;
        }

        case 183: { /* getcwd(buf, size) — 硬编码 "/" */
            char *buf = (char *)regs->ebx;
            uint32_t size = regs->ecx;
            if (!buf || size < 2) { regs->eax = (uint32_t)-34; break; }
            buf[0] = '/';
            buf[1] = 0;
            regs->eax = (uint32_t)buf;
            break;
        }

        case 12: {  /* chdir */
            const char *path = (const char *)regs->ebx;
            if (!path) { regs->eax = (uint32_t)-14; break; }
            uint32_t ino = vfs_lookup_path(path);
            if (ino == 0) { regs->eax = (uint32_t)-2; break; }
            char full[64];
            if (path[0] == '/') {
                int i = 0;
                while (path[i] && i < 63) { full[i] = path[i]; i++; }
                full[i] = 0;
            } else {
                int i = 0;
                while (current_process->cwd[i] && i < 63) { full[i] = current_process->cwd[i]; i++; }
                if (i > 1) full[i++] = '/';
                int j = 0;
                while (path[j] && i < 63) full[i++] = path[j++];
                full[i] = 0;
            }
            strcpy(current_process->cwd, full);
            regs->eax = 0;
            break;
        }


        case 39: {  /* mkdir(path, mode) */
            const char *path = (const char *)regs->ebx;
            int mode = (int)regs->ecx;
            uint32_t pino = 0;
            char name[64];
            int r = _resolve_parent_name(path, &pino, name, 64);
            if (r < 0) { regs->eax = (uint32_t)r; break; }
            extern int ext2_create_dir_at(uint32_t, const char *, uint32_t);
            regs->eax = (uint32_t)ext2_create_dir_at(pino, name, (uint32_t)(mode & 0777));
            break;
        }
        case 40: {  /* rmdir(path) */
            const char *path = (const char *)regs->ebx;
            uint32_t pino = 0;
            char name[64];
            int r = _resolve_parent_name(path, &pino, name, 64);
            if (r < 0) { regs->eax = (uint32_t)r; break; }
            extern int ext2_rmdir(uint32_t, const char *);
            regs->eax = (uint32_t)ext2_rmdir(pino, name);
            break;
        }
        case 296: {  /* mkdirat(dirfd, path, mode) */
            const char *path = (const char *)regs->ecx;
            int mode = (int)regs->edx;
            uint32_t pino = 0;
            char name[64];
            int r = _resolve_parent_name(path, &pino, name, 64);
            if (r < 0) { regs->eax = (uint32_t)r; break; }
            extern int ext2_create_dir_at(uint32_t, const char *, uint32_t);
            regs->eax = (uint32_t)ext2_create_dir_at(pino, name, (uint32_t)(mode & 0777));
            break;
        }

        case 10: {  /* unlink(pathname) —— rm 走这条 */
            const char *path = (const char *)regs->ebx;
            uint32_t pino = 0;
            char name[64];
            int r = _resolve_parent_name(path, &pino, name, 64);
            if (r < 0) { regs->eax = (uint32_t)r; break; }
            extern int ext2_unlink(uint32_t, const char *);
            int u = ext2_unlink(pino, name);
            regs->eax = (uint32_t)u;
            break;
        }
        case 301: {  /* unlinkat(dirfd, pathname, flags) */
            const char *path = (const char *)regs->ecx;
            int flags = (int)regs->edx;
            uint32_t pino = 0;
            char name[64];
            int r = _resolve_parent_name(path, &pino, name, 64);
            if (r < 0) { regs->eax = (uint32_t)r; break; }
            if (flags & 0x200) {   /* ★ AT_REMOVEDIR → rmdir */
                extern int ext2_rmdir(uint32_t, const char *);
                regs->eax = (uint32_t)ext2_rmdir(pino, name);
            } else {
                extern int ext2_unlink(uint32_t, const char *);
                regs->eax = (uint32_t)ext2_unlink(pino, name);
            }
            break;
        }

        case 5:     /* open(path, flags) */
        case 295: { /* openat(dirfd, path, flags) */
            const char *path;
            int flags;
            if (nr == 295) {
                path = (const char *)regs->ecx;
                flags = (int)regs->edx;
            } else {
                path = (const char *)regs->ebx;
                flags = (int)regs->ecx;
            }
            /* 空串 → 根目录；"." 交给 vfs_lookup_path（走 cwd） */
            if (path && path[0] == 0) {
                path = "/";
            }
            /* ★ 相对路径 → 绝对（基于 cwd）—— 让 O_CREAT 能处理 "newfile.txt" */
            char _absp[256];
            if (path && path[0] && path[0] != '/') {
                const char *cwd = (current_process && current_process->cwd[0])
                                ? current_process->cwd : "/";
                int i = 0;
                while (cwd[i] && i < 200) { _absp[i] = cwd[i]; i++; }
                if (i == 0) _absp[i++] = '/';
                else if (_absp[i-1] != '/') _absp[i++] = '/';
                const char *p = path;
                while (*p && i < 255) _absp[i++] = *p++;
                _absp[i] = 0;
                path = _absp;
            }

            /* ★ O_CREAT —— 文件不存在则创建 */
            if ((flags & 0x40) && path && path[0] == '/') {
                uint32_t existing = vfs_lookup_path(path);
                if (existing == 0) {
                    char ppath[256];
                    int pi = 0;
                    while (path[pi] && pi < 250) { ppath[pi] = path[pi]; pi++; }
                    ppath[pi] = 0;
                    int last_slash = -1;
                    for (int j = pi - 1; j >= 0; j--) {
                        if (ppath[j] == '/') { last_slash = j; break; }
                    }
                    if (last_slash >= 0) {
                        const char *_name_ptr = ppath + last_slash + 1;
                        if (_name_ptr[0] != 0) {
                            /* ★ 先拷 name，后面 ppath[1]=0 会覆盖它 */
                            char _namebuf[64];
                            int _ni = 0;
                            while (_name_ptr[_ni] && _ni < 63) { _namebuf[_ni] = _name_ptr[_ni]; _ni++; }
                            _namebuf[_ni] = 0;
                            ppath[last_slash] = 0;
                            if (ppath[0] == 0) { ppath[0] = '/'; ppath[1] = 0; }
                            uint32_t pino = vfs_lookup_path(ppath);
                            if (pino) {
                                extern int ext2_create_file_at(uint32_t, const char *, uint32_t);
                                int r = ext2_create_file_at(pino, _namebuf, 0644);
                                if (r < 0) {
                                    regs->eax = (uint32_t)-2;
                                    break;
                                }
                            }
                        }
                    }
                }
            }
            int fd = -1;
            for (int i = VFS_FD_FIRST; i < VFS_MAX_FD; i++) {
                if (!current_process->fd_table[i]) { fd = i; break; }
            }
            if (fd < 0) { regs->eax = (uint32_t)-24; break; }
            struct vfs_file *f = vfs_open(path, flags);
            if (!f) { regs->eax = (uint32_t)-2; break; }
            current_process->fd_table[fd] = f;
            regs->eax = (uint32_t)fd;
            break;
        }

        case 6: { /* close(fd) */
            int fd = (int)regs->ebx;
            /* ★ fd 0/1/2 现在是 console，close 要能关掉 */
            if (fd < 0 || fd >= VFS_MAX_FD) { regs->eax = (uint32_t)-9; break; }
            if (current_process->fd_table[fd]) {
                vfs_close(current_process->fd_table[fd]);
                current_process->fd_table[fd] = 0;
            }
            regs->eax = 0;
            break;
        }

        case 19: { /* lseek(fd, off, whence) */
            int fd = (int)regs->ebx;
            int32_t off = (int32_t)regs->ecx;
            int whence = (int)regs->edx;
            if (fd < 0 || fd >= VFS_MAX_FD) { regs->eax = (uint32_t)-9; break; }
            struct vfs_file *f = current_process->fd_table[fd];
            if (!f) { regs->eax = (uint32_t)-9; break; }
            int r = vfs_lseek(f, off, whence);
            regs->eax = (uint32_t)r;
            break;
        }


        case 258:   /* set_tid_address — register TID addr for clear_child_tid */
            regs->eax = current_process->pid;
            break;

        case 192: { /* mmap2 (i386) — only MAP_ANONYMOUS supported */
            uint32_t addr  = regs->ebx;
            uint32_t len   = regs->ecx;
            uint32_t flags = regs->esi;
            int      fd    = (int)regs->edi;

            if (len == 0)        { regs->eax = (uint32_t)-22; break; }
            /* ★ 判断分支：MAP_ANON 或 MAP_PRIVATE+fd 都行 */
            int is_anon = (flags & 0x20) ? 1 : 0;
            int is_file = (!is_anon && (flags & 0x02) && fd >= 0) ? 1 : 0;
            if (!is_anon && !is_file) { regs->eax = (uint32_t)-38; break; }
            if (is_anon && fd != -1 && fd != -2) { regs->eax = (uint32_t)-22; break; }

            /* 诊断 + 上限 —— 防止 pmm 被吃光 */
            serial_putc('m'); serial_putc('=');
            for (int sh = 28; sh >= 0; sh -= 4)
                serial_putc("0123456789abcdef"[(len >> sh) & 0xF]);
            serial_putc(' ');
            if (len > 0x1000000u) {      /* >16MB → 拒 */
                regs->eax = (uint32_t)-12;   /* -ENOMEM */
                break;
            }

            uint32_t pages = (len + 4095u) / 4096u;
            uint32_t total = pages * 4096u;

            /* mmap bump allocator: 512MB 起，避开 ELF (80MB)、栈 (240MB)、brk (256MB) */
            static uint32_t mmap_next = 0x20000000u;
            uint32_t vaddr;
            if ((flags & 0x10) && addr != 0) {   /* MAP_FIXED with valid addr */
                vaddr = addr;
            } else {
                vaddr = mmap_next;
                mmap_next += total;
                if (mmap_next >= 0xB0000000u) { regs->eax = (uint32_t)-12; break; }
            }

            int ok = 1;
            /* file 分支：拿 vfs_file 的 ino 和 pgoff */
            uint32_t _ino = 0, _pgoff = 0;
            if (is_file) {
                struct vfs_file *_f = current_process->fd_table[fd];
                if (!_f) { regs->eax = (uint32_t)-9; break; }
                _ino = _f->ino;
                _pgoff = regs->ebp;   /* mmap2 第 6 参数 = pgoff（页单位） */
                klog_printf(&klog_mm,   "[mm-file] fd=%d ino=%u pgoff=%u len=0x%x\n",
                        fd, _ino, _pgoff, len);
            }
            for (uint32_t i = 0; i < pages; i++) {
                void *phys = pmm_alloc_page();
                if (!phys) { ok = 0; break; }
                uint32_t va = vaddr + i * 4096u;
                vmm_map_page(va, (uint32_t)phys, PAGE_PRESENT | PAGE_RW | PAGE_USER);
                for (uint32_t j = 0; j < 4096u; j++) *(uint8_t *)(va + j) = 0;
                if (is_file) {
                    /* 从 ext2 读对应页数据 */
                    extern int ext2_read_range(uint32_t, uint32_t, uint8_t *, uint32_t);
                    ext2_read_range(_ino, (_pgoff + i) * 4096u, (uint8_t *)va, 4096u);
                    if (i == 0) {
                        klog_printf(&klog_mm,   "[mm-file] @va=0x%x first4: %02x %02x %02x %02x\n",
                                va, ((uint8_t*)va)[0], ((uint8_t*)va)[1],
                                ((uint8_t*)va)[2], ((uint8_t*)va)[3]);
                    }
                }
            }
            regs->eax = ok ? vaddr : (uint32_t)-12;
            break;
        }


        case 320: {  /* utimensat(dirfd, path, times, flags) */
            const char *path = (const char *)regs->ecx;
            uint32_t ino = vfs_lookup_path(path);
            if (ino == 0) { regs->eax = (uint32_t)-2; break; }   /* -ENOENT → touch 会走 O_CREAT */
            regs->eax = 0;
            break;
        }
        case 271: {  /* utimes(path, times) */
            const char *path = (const char *)regs->ebx;
            uint32_t ino = vfs_lookup_path(path);
            if (ino == 0) { regs->eax = (uint32_t)-2; break; }
            regs->eax = 0;
            break;
        }
        case 299: {  /* futimesat(dirfd, path, times) */
            const char *path = (const char *)regs->ecx;
            uint32_t ino = vfs_lookup_path(path);
            if (ino == 0) { regs->eax = (uint32_t)-2; break; }
            regs->eax = 0;
            break;
        }
        case 33: {  /* access(pathname, mode) — ld.so / glibc 用来检查文件可访问 */
            const char *path = (const char *)regs->ebx;
            int mode = (int)regs->ecx;
            uint32_t ino = vfs_lookup_path(path);
            klog_printf(&klog_vfs,  "[access] '%s' mode=%d -> ino=%u\n", path ? path : "?", mode, ino);
            if (ino == 0) { regs->eax = (uint32_t)-2; break; }   /* -ENOENT */
            /* 我们没权限系统 —— 存在即可访问 */
            regs->eax = 0;
            break;
        }
        case 311:   /* set_robust_list — glibc/pthread 启动 */
        case 386:   /* rseq — 不实现，返 -ENOSYS 让 glibc fallback */
            regs->eax = (uint32_t)-38;
            break;
        case 168:   /* poll — ★ 返 -ENOSYS 让 busybox sh fallback 到阻塞 read
                       返 0 会让 sh 认为 "stdin 空" 立即 exit → init 循环重启 sh */
            regs->eax = (uint32_t)-38;
            break;
        case 240: {  /* futex — stub：单线程不需要真等 */
            regs->eax = 0;
            break;
        }
        case 78: {  /* gettimeofday(tv, tz) — stub 返回 1970 */
            uint32_t *tv = (uint32_t *)regs->ebx;
            if (tv) { tv[0] = 0; tv[1] = 0; }
            regs->eax = 0;
            break;
        }
        case 85: {  /* readlink(path, buf, bufsiz) — stub EINVAL */
            regs->eax = (uint32_t)-22;
            break;
        }

        case 224:   /* gettid */
            regs->eax = current_process->pid;
            break;

        case 173:  /* rt_sigreturn — glibc i386 __restore_rt uses 173 */
        case 119: {  /* sigreturn — restore pt_regs from sigframe */
            if (!current_process) { regs->eax = (uint32_t)-1; break; }
            uint32_t useresp = regs->useresp;
            if (useresp < 8) { regs->eax = (uint32_t)-1; break; }

            /* ★ 实测: handler 返回 + restorer 后 useresp = new_esp + 8
             *   (glibc handler ret 多弹 4 字节) → sigframe = useresp - 8
             *   之前写成 -4 → saved 读偏 4 字节 (eip→cs, uesp→ss, ds→int_no=0x80) */
            struct vik_sigframe *sf = (struct vik_sigframe *)(useresp - 8);
            pt_regs saved = sf->saved;
            klog_printf(&klog_sched, "[sigreturn] before: eip=0x%x uesp=0x%x ds=0x%x; saved: eip=0x%x uesp=0x%x ds=0x%x\n",
                        regs->eip, regs->useresp, regs->ds,
                        saved.eip, saved.useresp, saved.ds);
            *regs = saved;
            klog_printf(&klog_sched, "[sigreturn] after: eip=0x%x uesp=0x%x ds=0x%x\n",
                        regs->eip, regs->useresp, regs->ds);
            /* *regs = saved restores eip/useresp/eflags/eax/etc.
             * int_no/err_code are overwritten — but iret doesn't use them. */
            break;
        }

        case 174: { /* rt_sigaction(sig, act, oact, sigsetsize) — 真实现 */
            int sig = (int)regs->ebx;
            uint32_t *act  = (uint32_t *)regs->ecx;
            uint32_t *oact = (uint32_t *)regs->edx;
            if (sig < 1 || sig >= 32) { regs->eax = (uint32_t)-22; break; }

            /* i386 kernel_sigaction ABI (glibc i386 传给 kernel 就是这个):
             *   sa_handler  @ 0   → act[0]
             *   sa_flags    @ 4   → act[1]   (glibc 会给 | SA_RESTORER)
             *   sa_restorer @ 8   → act[2]   (glibc 填 &__restore_rt)
             *   sa_mask     @ 12  → act[3], act[4]  (sigset_t = 8B)
             *   Total 20 bytes.
             */
            if (oact) {
                oact[0] = current_process->sig_handlers[sig];
                oact[1] = current_process->sig_flags[sig];
                oact[2] = current_process->sig_restorer[sig];
                oact[3] = 0;
                oact[4] = 0;
            }
            if (act) {
                current_process->sig_handlers[sig] = act[0];
                current_process->sig_flags[sig]    = act[1];
                current_process->sig_restorer[sig] = act[2];
            }
            regs->eax = 0;
            break;
        }

        case 175: { /* rt_sigprocmask(how, set, oldset, sigsetsize) — 真实现 */
            int how = (int)regs->ebx;
            uint32_t *set = (uint32_t *)regs->ecx;
            uint32_t *old = (uint32_t *)regs->edx;

            if (old) {
                old[0] = current_process->sig_mask;
                old[1] = 0;
            }
            if (set) {
                uint32_t m = set[0];
                if      (how == 0) current_process->sig_mask |=  m;   /* SIG_BLOCK */
                else if (how == 1) current_process->sig_mask &= ~m;   /* SIG_UNBLOCK */
                else if (how == 2) current_process->sig_mask  =  m;   /* SIG_SETMASK */
                else { regs->eax = (uint32_t)-22; break; }
            }
            regs->eax = 0;
            break;
        }


        case 125:   /* mprotect: all pages RWX, pretend OK */
            regs->eax = 0;
            break;

        case 146: { /* writev: dump each iovec via vga_putc */
            struct iovec { uint32_t base; uint32_t len; } *iov;
            uint32_t n, i, k, total = 0;
            iov = (struct iovec *)regs->ecx;
            n   = regs->edx;
            for (i = 0; i < n; i++) {
                const char *b = (const char *)iov[i].base;
                for (k = 0; k < iov[i].len; k++) vga_putc(b[k]);
                total += iov[i].len;
            }
            regs->eax = total;
            break;
        }

        case 191: { /* ugetrlimit */
            uint32_t *rl = (uint32_t *)regs->ecx;
            if (rl) { rl[0] = 0xFFFFFFFFu; rl[1] = 0xFFFFFFFFu; }
            regs->eax = 0;
            break;
        }

        case 355: { /* getrandom */
            uint8_t *buf = (uint8_t *)regs->ebx;
            uint32_t len = regs->ecx, i;
            for (i = 0; i < len; i++) buf[i] = (uint8_t)(i * 37 + 13);
            regs->eax = len;
            break;
        }

        case 265: { /* clock_gettime */
            uint32_t *tp = (uint32_t *)regs->ecx;
            if (tp) { tp[0] = 1; tp[1] = 0; }
            regs->eax = 0;
            break;
        }

        case 403: { /* clock_gettime64 */
            uint32_t *tp = (uint32_t *)regs->ecx;
            if (tp) { tp[0] = 1; tp[1] = 0; tp[2] = 0; tp[3] = 0; }
            regs->eax = 0;
            break;
        }

        case 305: { /* readlinkat */
            const char *path = (const char *)regs->ecx;
            char *buf = (char *)regs->edx;
            uint32_t bufsiz = regs->esi;
            static const char target[] = "/proc/self/exe";
            if (path) {
                int i, match = 1;
                for (i = 0; target[i] || path[i]; i++) {
                    if (target[i] != path[i]) { match = 0; break; }
                }
                if (match) {
                    static const char val[] = "/bin/busybox";
                    uint32_t n = 12;
                    if (n > bufsiz) n = bufsiz;
                    for (uint32_t k = 0; k < n; k++) buf[k] = val[k];
                    regs->eax = n;
                    break;
                }
            }
            regs->eax = (uint32_t)-2;
            break;
        }


        case SYS_write: {
            /* write(fd, buf, len) —— fd_table[fd] 有值 → vfs；否则 fd=1/2 → VGA */
            uint32_t fd  = regs->ebx;
            const char *buf = (const char *)regs->ecx;
            uint32_t len = regs->edx;

            if (current_process && fd < VFS_MAX_FD && current_process->fd_table[fd]) {
                struct vfs_file *f = current_process->fd_table[fd];
                int r = vfs_write(f, buf, len);
                regs->eax = (uint32_t)r;
                break;
            }
            /* 否则 → VGA (fd=1 stdout / fd=2 stderr) */
            for (uint32_t i = 0; i < len; i++) {
                vga_putc(buf[i]);
            }
            regs->eax = len;
            break;
        }
        case 1:     /* exit(code) —— 老 SYS_exit，pietest/老程序走这条 */
        case 252: { /* exit_group */
            current_process->exit_code = (int)regs->ebx;
            current_process->state = 3;   /* TASK_ZOMBIE */
            kprintf("[exit] pid=%d code=%d\n",
                    current_process->pid, (int)regs->ebx);
            process_mark_zombie();        /* ★ 进 zombie_list，让 parent wait4 找到 */
            schedule();
            break;                        /* ★ 删 while(1) hlt —— 让 RESTORE_ALL iret 到下一个 */
        }
        case 24:   /* getuid */
        case 49:   /* geteuid */
        case 50:   /* getegid */
            regs->eax = 0;
            break;
        case 37: {  /* kill(pid, sig) — 真实现 */
            int _pid = (int)regs->ebx;
            int _sig = (int)regs->ecx;
            regs->eax = (uint32_t)do_kill(_pid, _sig);
            break;
        }
        case 47:   /* getpgrp */
        case 132:  /* getpgid */
        case 147:  /* getsid */
            regs->eax = (uint32_t)g_fg_pgrp;
            break;
        case 109:  /* setpgid(pid, pgid) — 更新状态 */
            if (regs->ebx == 0 || regs->ebx == (uint32_t)(current_process ? current_process->pid : 1)) {
                /* pid=0 or pid=my_pid → 设我自己 */
                g_fg_pgrp = (regs->ecx == 0) ? 
                    (current_process ? (int)current_process->pid : 1) : (int)regs->ecx;
            }
            regs->eax = 0;
            break;
        case 57:   /* setpgid(pid, pgid) — i386 老号 (glibc i386 用这个) */
            if (regs->ebx == 0 || regs->ebx == (uint32_t)(current_process ? current_process->pid : 1)) {
                g_fg_pgrp = (regs->ecx == 0) ?
                    (current_process ? (int)current_process->pid : 1) : (int)regs->ecx;
            }
            regs->eax = 0;
            break;
        case 65:   /* setpgrp — 等价 setpgid(0,0) */
            g_fg_pgrp = current_process ? (int)current_process->pid : 1;
            regs->eax = (uint32_t)g_fg_pgrp;
            break;
        case 66:   /* setsid — 新 session,自己成 leader */
            g_fg_pgrp = current_process ? (int)current_process->pid : 1;
            regs->eax = (uint32_t)g_fg_pgrp;
            break;
        case 221:  /* fcntl64(fd, cmd, arg) — falls through to case 55 */
        case 55: { /* fcntl */
            int fd  = (int)regs->ebx;
            int cmd = (int)regs->ecx;
            int arg = (int)regs->edx;
            if (fd < 0 || fd >= VFS_MAX_FD) { regs->eax = (uint32_t)-9; break; }
            struct vfs_file *f = current_process->fd_table[fd];
            if (!f) { regs->eax = (uint32_t)-9; break; }
            if (cmd == 3) {  /* F_GETFL — return fd's open flags */
                regs->eax = f->flags;
            } else if (cmd == 4) {  /* F_SETFL */
                f->flags = (uint32_t)arg;
                regs->eax = 0;
            } else if (cmd == 0 || cmd == 1030) {   /* F_DUPFD / F_DUPFD_CLOEXEC */
                int lo = arg < VFS_FD_FIRST ? VFS_FD_FIRST : arg;
                int got = -1;
                for (int i = lo; i < VFS_MAX_FD; i++) {
                    if (!current_process->fd_table[i]) {
                        current_process->fd_table[i] = f;
                        f->refcount++;
                        got = i;
                        break;
                    }
                }
                regs->eax = got >= 0 ? (uint32_t)got : (uint32_t)-24;  /* EMFILE */
            } else if (cmd == 1 || cmd == 2) {
                /* F_GETFD / F_SETFD —— 简单返回 0 */
                regs->eax = 0;
            } else {
                regs->eax = (uint32_t)-22;   /* EINVAL */
            }
            break;
        }

        case 41: {  /* dup(oldfd) */
            int oldfd = (int)regs->ebx;
            if (oldfd < 0 || oldfd >= VFS_MAX_FD) { regs->eax = (uint32_t)-9; break; }
            struct vfs_file *f = current_process->fd_table[oldfd];
            if (!f) { regs->eax = (uint32_t)-9; break; }
            int got = -1;
            for (int i = VFS_FD_FIRST; i < VFS_MAX_FD; i++) {
                if (!current_process->fd_table[i]) {
                    current_process->fd_table[i] = f;
                    f->refcount++;
                    got = i;
                    break;
                }
            }
            regs->eax = got >= 0 ? (uint32_t)got : (uint32_t)-24;
            break;
        }

        case 63: {  /* dup2(oldfd, newfd) */
            int oldfd = (int)regs->ebx;
            int newfd = (int)regs->ecx;
            if (oldfd < 0 || oldfd >= VFS_MAX_FD ||
                newfd < 0 || newfd >= VFS_MAX_FD) { regs->eax = (uint32_t)-9; break; }
            if (oldfd == newfd) {
                regs->eax = current_process->fd_table[oldfd] ? (uint32_t)newfd : (uint32_t)-9;
                break;
            }
            struct vfs_file *f = current_process->fd_table[oldfd];
            if (!f) { regs->eax = (uint32_t)-9; break; }
            if (current_process->fd_table[newfd]) {
                vfs_close(current_process->fd_table[newfd]);
            }
            current_process->fd_table[newfd] = f;
            f->refcount++;
            regs->eax = (uint32_t)newfd;
            break;
        }

        case 3: {  /* SYS_read: fd==0 keyboard (blocking), fd>=3 vfs */
            int fd = (int)regs->ebx;
            if (fd == 0) {
                uint32_t saved_esp = current_process->esp;
                char *buf = (char *)regs->ecx;
                uint32_t len = regs->edx;
                if (len == 0) { regs->eax = 0; break; }
                while (1) {
                    int c = keyboard_getchar();
                    if (c >= 0) {
                        buf[0] = (char)c;
                        regs->eax = 1;
                        break;
                    }
                    __asm__ volatile("sti; hlt; cli");
                }
                current_process->esp = saved_esp;
            } else if (fd >= VFS_FD_FIRST && fd < VFS_MAX_FD) {
                struct vfs_file *f = current_process->fd_table[fd];
                if (!f) { regs->eax = (uint32_t)-9; break; }
                int r = vfs_read(f, (void *)regs->ecx, regs->edx);
                regs->eax = (uint32_t)r;
            } else {
                regs->eax = (uint32_t)-9;
            }
            break;
        }
                case SYS_ioctl: {
            uint32_t req = regs->ecx;
            void *arg = (void *)regs->edx;

            struct termios_linux {
                uint32_t c_iflag, c_oflag, c_cflag, c_lflag;
                uint8_t  c_line, c_cc[19];
            } __attribute__((packed));

            struct termios2_linux {
                uint32_t c_iflag, c_oflag, c_cflag, c_lflag;
                uint8_t  c_line, c_cc[19];
                uint32_t c_ispeed, c_ospeed;
            } __attribute__((packed));

            if (req == 0x5401) {                   /* TCGETS (36 字节) */
                if (!arg) { regs->eax = (uint32_t)-14; break; }
                struct termios_linux *t = (struct termios_linux *)arg;
                t->c_iflag = 0x0500;
                t->c_oflag = 0x0005;
                t->c_cflag = 0x0cbf;
                t->c_lflag = 0x823b;
                t->c_line  = 0;
                for (int i = 0; i < 19; i++) t->c_cc[i] = 0;
                t->c_cc[0] = 0x03; t->c_cc[1] = 0x1c;  t->c_cc[2] = 0x7f;
                t->c_cc[3] = 0x15; t->c_cc[4] = 0x04;  t->c_cc[6] = 1;
                t->c_cc[8] = 0x11; t->c_cc[9] = 0x13;  t->c_cc[10] = 0x1a;
                t->c_cc[12] = 0x12; t->c_cc[13] = 0x0f; t->c_cc[14] = 0x17; t->c_cc[15] = 0x16;
                regs->eax = 0;
            } else if (req == 0x802C542A) {        /* TCGETS2 (44 字节) —— glibc 2.35+ 首调 */
                if (!arg) { regs->eax = (uint32_t)-14; break; }
                struct termios2_linux *t = (struct termios2_linux *)arg;
                t->c_iflag = 0x0500;
                t->c_oflag = 0x0005;
                t->c_cflag = 0x0cbf;
                t->c_lflag = 0x823b;
                t->c_line  = 0;
                for (int i = 0; i < 19; i++) t->c_cc[i] = 0;
                t->c_cc[0] = 0x03; t->c_cc[1] = 0x1c;  t->c_cc[2] = 0x7f;
                t->c_cc[3] = 0x15; t->c_cc[4] = 0x04;  t->c_cc[6] = 1;
                t->c_cc[8] = 0x11; t->c_cc[9] = 0x13;  t->c_cc[10] = 0x1a;
                t->c_cc[12] = 0x12; t->c_cc[13] = 0x0f; t->c_cc[14] = 0x17; t->c_cc[15] = 0x16;
                t->c_ispeed = 0x0f;
                t->c_ospeed = 0x0f;
                regs->eax = 0;
            } else if (req == 0x5402 || req == 0x5403 || req == 0x5404 ||
                       req == 0x402C542B || req == 0x402C542C || req == 0x402C542D) {
                /* TCSETS 系列 —— 假装成功 */
                regs->eax = 0;
            } else if (req == 0x5413) {            /* TIOCGWINSZ */
                struct { uint16_t row, col, xpix, ypix; } *ws = (void *)arg;
                if (!ws) { regs->eax = (uint32_t)-14; break; }
                ws->row = 25; ws->col = 80; ws->xpix = 0; ws->ypix = 0;
                regs->eax = 0;
            } else if (req == 0x540F) {   /* TIOCGPGRP — 前台 pgrp (读) */
                if (!arg) { regs->eax = (uint32_t)-14; break; }
                *(int *)arg = g_fg_pgrp;
                regs->eax = 0;
            } else if (req == 0x5410) {   /* TIOCSPGRP — 前台 pgrp (写) */
                if (arg) g_fg_pgrp = *(int *)arg;
                regs->eax = 0;
            } else {
                regs->eax = (uint32_t)-25;
            }
            break;
        }

        case SYS_uname: {
            struct { char sysname[65]; char nodename[65]; char release[65]; char version[65]; char machine[65]; char domainname[65]; } *u = (void *)regs->ebx;
            if (!u) { regs->eax = (uint32_t)-14; break; }
            strcpy(u->sysname,   "Linux");       /* 保持兼容 busybox/glibc */
            strcpy(u->nodename,  "VIKI-OS");
            strcpy(u->release,   "0.3");
            strcpy(u->version,   "#1 VIK");
            strcpy(u->machine,   "i686");
            strcpy(u->domainname, "(none)");
            regs->eax = 0;
            break;
        }
        case SYS_set_thread_area: {
            struct user_desc {
                uint32_t entry_number;
                uint32_t base_addr;
                uint32_t limit;
                uint32_t flags;
            } *ud = (void *)regs->ebx;
            if (!ud) { regs->eax = (uint32_t)-14; break; }

            uint32_t entry = ud->entry_number;
            if (entry == 0xFFFFFFFFu) entry = GDT_TLS;
            if (entry != GDT_TLS) {
                regs->eax = (uint32_t)-22;   /* EINVAL */
                break;
            }

            /* reject unsupported user_desc flags */
            if (!(ud->flags & 0x01)                /* must be seg_32bit */
                || ((ud->flags >> 1) & 3) != 0     /* must be data (contents=0) */
                || (ud->flags & 0x08)              /* must be RW (read_exec_only=0) */
                || (ud->flags & 0x20)              /* must be present */
                || (ud->flags & 0x80)) {           /* lm=0 on 32-bit */
                regs->eax = (uint32_t)-22;
                break;
            }

            uint8_t access = 0xF2;   /* P | DPL3 | S | data | RW */
            uint8_t gran = 0x40;     /* D/B = 1 (32-bit) */
            if (ud->flags & 0x10) gran |= 0x80;   /* limit_in_pages → G=1 */

            gdt_set_gate_raw(entry, ud->base_addr, ud->limit, access, gran);
            current_process->tls_base  = ud->base_addr;
            current_process->tls_limit = ud->limit;
            current_process->tls_gran  = gran;
            ud->entry_number = entry;
            regs->eax = 0;
            break;
        }
        case SYS_getpid:
            regs->eax = current_process ? current_process->pid : 1;
            break;
        case SYS_ls:
           ext2_list_root();  /* 直接调用咱们刚才写好的打印目录函数 */
           regs->eax = 0;
           break;

        case SYS_cat:
        /* 暂时留空，下一波再写读文件逻辑 */
        regs->eax = 0;
        break;

        default:
        klog_printf(&klog_unk,  "[SC-UNK] nr=%u ebx=0x%x ecx=0x%x edx=0x%x\n", nr, regs->ebx, regs->ecx, regs->edx);
    klog_printf(&klog_unk, "[syscall] unknown nr=%u\n", nr);
            regs->eax = (uint32_t)-38;   /* -ENOSYS */
            break;
    }

    /* ★ B4+B6: iret 前投递信号 (regs->cs from int 0x80 is user cs) */
    if (regs && (regs->cs & 3) != 0) {
        deliver_signals(regs);
    }
}

void syscall_init(void) {
    /* IDT 门已在 interrupt_init 里设过，这里只做日志 */
    vga_puts("Syscall subsystem initialized (int 0x80).\n");
}

/*
 * 内核态自测：直接构造 pt_regs 调 handler，不真发 int 0x80。
 * 验证分发逻辑，不用切 ring3。
 */
void syscall_selftest(void) {
    struct pt_regs r;
    /* 清零 */
    uint8_t *p = (uint8_t *)&r;
    for (unsigned i = 0; i < sizeof(r); i++) p[i] = 0;

    const char msg[] = "[selftest] hello via syscall_write\n";
    r.eax = SYS_write;
    r.ebx = 1;
    r.ecx = (uint32_t)msg;
    r.edx = sizeof(msg) - 1;

    syscall_handler(&r);
    vga_printf("[selftest] write returned %u\n", r.eax);
}
