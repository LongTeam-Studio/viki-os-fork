#include "../include/string.h"
#include "../include/vfs.h"
#include "../include/ext2.h"
#include "../include/kmalloc.h"
#include "../include/process.h"

struct vfs_file *vfs_open_ext2_impl(const char *path, int flags) {
    if (!path) return 0;
    uint32_t ino = ext2_lookup_path(path);
    if (ino == 0) return 0;

    ext2_inode_t inode;
    ext2_read_inode(ino, &inode);

    struct vfs_file *f = (struct vfs_file *)kmalloc(sizeof(struct vfs_file));
    if (!f) return 0;

    f->ino = ino;
    f->size = inode.i_size;
    f->mode = inode.i_mode;
    f->offset = 0;
    f->flags = (uint32_t)flags;
    f->refcount = 1;
    return f;
}

void vfs_close(struct vfs_file *f) {
    if (f && --f->refcount <= 0) kfree(f);
}

int vfs_read_ext2_impl(struct vfs_file *f, void *buf, uint32_t len) {
    if (!f || !buf) return -1;
    if ((f->mode & 0xF000) == 0x4000) return -1;
    if (f->offset >= f->size) return 0;

    int n = ext2_read_range(f->ino, f->offset, (uint8_t *)buf, len);
    if (n > 0) f->offset += (uint32_t)n;
    return n;
}

int vfs_lseek(struct vfs_file *f, int32_t off, int whence) {
    if (!f) return -1;
    int32_t new_off;
    switch (whence) {
        case 0: new_off = off; break;
        case 1: new_off = (int32_t)f->offset + off; break;
        case 2: new_off = (int32_t)f->size + off; break;
        default: return -1;
    }
    if (new_off < 0) return -1;
    f->offset = (uint32_t)new_off;
    return new_off;
}


static uint8_t mode_to_dtype(uint16_t mode) {
    switch (mode & 0xF000) {
        case 0x4000: return 4;   /* DT_DIR */
        case 0x8000: return 8;   /* DT_REG */
        case 0xA000: return 10;  /* DT_LNK */
        case 0x2000: return 2;   /* DT_CHR */
        case 0x6000: return 6;   /* DT_BLK */
        case 0x1000: return 1;   /* DT_FIFO */
        case 0xC000: return 12;  /* DT_SOCK */
        default:     return 0;   /* DT_UNKNOWN */
    }
}

int vfs_getdents64_ext2_impl(struct vfs_file *f, void *buf, uint32_t count) {
    uint8_t *out = (uint8_t *)buf;
    uint32_t written = 0;
    uint32_t off = f ? f->offset : 0;

    if (!f) return -1;
    if ((f->mode & 0xF000) != 0x4000) return -1;

    while (written + 24 <= count) {
        char name[256];
        uint32_t ino = 0;
        uint8_t type = 0;
        int r = ext2_dir_next(f->ino, &off, name, &ino, &type);
        if (r < 0) break;
        if (r == 0) continue;

        /* d_type 从 inode mode 拿 —— 比 ext2_file_type 靠谱 */
        ext2_inode_t eino;
        ext2_read_inode(ino, &eino);
        type = mode_to_dtype(eino.i_mode);

        uint32_t nlen = 0;
        while (name[nlen]) nlen++;
        uint32_t reclen = (19 + nlen + 1 + 7) & ~7u;
        if (written + reclen > count) break;

        uint8_t *p = out + written;
        uint64_t v_ino = ino;
        uint64_t v_off = off;
        uint16_t v_rl = (uint16_t)reclen;
        memcpy(p + 0, &v_ino, 8);
        memcpy(p + 8, &v_off, 8);
        memcpy(p + 16, &v_rl, 2);
        p[18] = type;
        for (uint32_t i = 0; i < nlen; i++) p[19 + i] = name[i];
        p[19 + nlen] = 0;

        written += reclen;
        f->offset = off;
    }
    return (int)written;
}

int vfs_stat64_ino_ext2_impl(uint32_t ino, void *stat_buf) {
    if (ino == 0 || !stat_buf) return -2;
    ext2_inode_t inode;
    ext2_read_inode(ino, &inode);

    struct linux_stat64 *st = (struct linux_stat64 *)stat_buf;
    memset(st, 0, sizeof(*st));
    st->st_dev = 0;
    st->__st_ino = ino;
    st->st_mode = inode.i_mode;
    st->st_nlink = inode.i_links_count;
    st->st_uid = inode.i_uid;
    st->st_gid = inode.i_gid;
    st->st_size = inode.i_size;
    st->st_blksize = 4096;
    st->st_blocks = (inode.i_size + 511) / 512;
    st->st_atime = inode.i_atime;
    st->st_mtime = inode.i_mtime;
    st->st_ctime = inode.i_ctime;
    st->st_ino = ino;
    return 0;
}

int vfs_stat64_path_ext2_impl(const char *path, void *stat_buf) {
    if (!path || !stat_buf) return -14;
    uint32_t ino = ext2_lookup_path(path);
    if (ino == 0) return -2;
    return vfs_stat64_ino(ino, stat_buf);
}


/* ================== logfs 虚拟文件系统 ================== */
#include "../include/klog.h"
#include "../include/vga.h"
#include "../include/vga.h"

/* ★ console 占位 vfs_file —— 给 fd 0/1/2 */
static struct vfs_file g_console_file;
static int g_console_inited = 0;

struct vfs_file *vfs_get_console(void) {
    if (!g_console_inited) {
        memset(&g_console_file, 0, sizeof(g_console_file));
        g_console_file.ino = 0;
        g_console_file.mode = 020666;
        g_console_file.refcount = 999;
        g_console_file.node = 0;
        g_console_inited = 1;
    }
    return &g_console_file;
}


#define LOGFS_MASK      0x80000000u
#define LOGFS_INO_ROOT  0x80000001u
#define LOGFS_INO_SC    0x80000002u
#define LOGFS_INO_SCHED 0x80000003u
#define LOGFS_INO_FR    0x80000004u
#define LOGFS_INO_UNK   0x80000005u
#define LOGFS_INO_VFS   0x80000006u
#define LOGFS_INO_MM    0x80000007u
#define LOGFS_INO_EXEC  0x80000008u

static int str_eq(const char *a, const char *b) {
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return *a == *b;
}

/* 路径 → inode。logfs 前缀特判，其余回 ext2 */

/* ================== procfs 前向声明 ================== */
#define VFS_PROCFS_BASE      0x90000000u
#define VFS_PROCFS_ROOT_INO  0x90000000u
#define VFS_PROCFS_END       (VFS_PROCFS_BASE + 0x1000000u)

static uint32_t procfs_lookup(const char *path);
static int procfs_read(struct vfs_file *f, void *buf, uint32_t len);
static int procfs_getdents(struct vfs_file *f, uint8_t *out, uint32_t count);

uint32_t vfs_lookup_path(const char *path) {
    static int _virt_inited = 0;
    if (!_virt_inited) { vfs_virtual_init(); _virt_inited = 1; }
    /* ★ 相对路径 → 绝对 —— 基于 current_process->cwd */
    char _relbuf[256];
    if (path && path[0] && path[0] != '/') {
        extern process_t *current_process;
        const char *_cwd = (current_process && current_process->cwd[0]) ? current_process->cwd : "/";

        if (path[0] == '.' && path[1] == 0) {
            path = _cwd;
        } else {
            const char *_p = path;
            while (_p[0] == '.' && _p[1] == '/') _p += 2;
            int _i = 0;
            const char *_c = _cwd;
            while (*_c && _i < 200) _relbuf[_i++] = *_c++;
            if (_i == 0) _relbuf[_i++] = '/';
            else if (_relbuf[_i-1] != '/') _relbuf[_i++] = '/';
            while (*_p && _i < 255) _relbuf[_i++] = *_p++;
            _relbuf[_i] = 0;
            path = _relbuf;
        }
    }
    if (!path || path[0] != '/') return 0;

    /* strip trailing slash (Linux behavior) —— 修 /proc/1/ → /proc/1 */
    {
        static char _sl[256];
        int _n = 0;
        while (path[_n] && _n < 255) _n++;
        while (_n > 1 && path[_n-1] == '/') _n--;
        int _i = 0;
        while (_i < _n) { _sl[_i] = path[_i]; _i++; }
        _sl[_n] = 0;
        path = _sl;
    }
    if (path[1]=='d' && path[2]=='e' && path[3]=='b' && path[4]=='u' &&
        path[5]=='g' && path[6]=='_' && path[7]=='l' && path[8]=='o' &&
        path[9]=='g' && (path[10]==0 || path[10]=='/')) {
        if (path[10] == 0) return LOGFS_INO_ROOT;
        const char *n = path + 11;
        if (n[0] == 0) return LOGFS_INO_ROOT;
        if (str_eq(n, "sc"))      return LOGFS_INO_SC;
        if (str_eq(n, "sched"))   return LOGFS_INO_SCHED;
        if (str_eq(n, "fr"))      return LOGFS_INO_FR;
        if (str_eq(n, "unknown")) return LOGFS_INO_UNK;
        if (str_eq(n, "vfs"))     return LOGFS_INO_VFS;
        if (str_eq(n, "mm"))      return LOGFS_INO_MM;
        if (str_eq(n, "exec"))    return LOGFS_INO_EXEC;
        return 0;
    }
    uint32_t _v = vfs_lookup_virtual(path);
    if (_v) return _v;
    uint32_t _ino = ext2_lookup_path(path);
    klog_printf(&klog_vfs, "[lookup] '%s' -> %u\n", path, _ino);
    return _ino;
}

static struct klog_ring *logfs_ring(uint32_t ino) {
    if (ino == LOGFS_INO_SC)    return &klog_sc;
    if (ino == LOGFS_INO_SCHED) return &klog_sched;
    if (ino == LOGFS_INO_FR)    return &klog_fr;
    if (ino == LOGFS_INO_UNK)   return &klog_unk;
    if (ino == LOGFS_INO_VFS)   return &klog_vfs;
    if (ino == LOGFS_INO_MM)    return &klog_mm;
    if (ino == LOGFS_INO_EXEC)  return &klog_exec;
    return 0;
}

/* 覆盖 vfs_open —— logfs 分派 */
struct vfs_file *vfs_open(const char *path, int flags) {
    if (!path) return 0;
    uint32_t ino = vfs_lookup_path(path);
    if (ino == 0) return 0;

    struct vfs_file *f = (struct vfs_file *)kmalloc(sizeof(struct vfs_file));
    if (!f) return 0;
    memset(f, 0, sizeof(*f));

    struct vfs_node *_n = vfs_get_node(ino);
    if (_n) {
        f->ino = ino;
        f->size = 0;
        f->mode = 0100666;
        f->offset = 0;
        f->flags = (uint32_t)flags;
        f->node = _n;
        f->refcount = 1;
        return f;
    }

    if (ino >= VFS_PROCFS_BASE && ino < VFS_PROCFS_END) {
        uint32_t _fid = ino & 0xFF;
        f->ino = ino;
        f->size = (_fid == 0) ? 4096 : 0;
        f->mode = (_fid == 0) ? 0040755 : 0100444;   /* dir if fid==0, else regular */
        f->offset = 0;
        f->flags = (uint32_t)flags;
        f->node = 0;
        f->refcount = 1;
        return f;
    }

    if (ino & LOGFS_MASK) {
        f->ino = ino;
        f->size = 4096;
        f->mode = (ino == LOGFS_INO_ROOT) ? 0040755 : 0100444;
        f->offset = 0;
        f->flags = (uint32_t)flags;
        f->refcount = 1;
        return f;
    }
    ext2_inode_t inode;
    ext2_read_inode(ino, &inode);

    /* ★ O_TRUNC (0x200) —— 只对 regular 文件 */
    if ((flags & 0x200) && (inode.i_mode & 0xF000) == 0x8000 && inode.i_size > 0) {
        extern void ext2_truncate(uint32_t ino);
        ext2_truncate(ino);
        ext2_read_inode(ino, &inode);   /* 重读 */
    }

    f->ino = ino;
    f->size = inode.i_size;
    f->mode = inode.i_mode;
    f->offset = 0;
    f->flags = (uint32_t)flags;
    f->node = 0;
    f->refcount = 1;
    return f;
}

/* logfs_read —— klog_ring 读 */
int vfs_read(struct vfs_file *f, void *buf, uint32_t len) {
    if (!f || !buf) return -1;
    if (f->ino >= VFS_PROCFS_BASE && f->ino < VFS_PROCFS_END) {
        int n = procfs_read(f, buf, len);
        if (n > 0) f->offset += (uint32_t)n;
        return n;
    }
    if (f->node && f->node->ops && f->node->ops->read) {
        int n = f->node->ops->read(f->node, buf, f->offset, len);
        if (n > 0) f->offset += (uint32_t)n;
        return n;
    }
    if (f->ino & LOGFS_MASK) {
        struct klog_ring *log = logfs_ring(f->ino);
        if (!log) return -1;
        int n = klog_read(log, f->offset, (char *)buf, len);
        if (n > 0) f->offset += (uint32_t)n;
        return n;
    }
    if ((f->mode & 0xF000) == 0x4000) return -1;
    if (f->offset >= f->size) return 0;
    int n = ext2_read_range(f->ino, f->offset, (uint8_t *)buf, len);
    if (n > 0) f->offset += (uint32_t)n;
    return n;
}

/* logfs stat —— S_IFDIR / S_IFREG */
int vfs_stat64_ino(uint32_t ino, void *stat_buf) {
    if (ino == 0 || !stat_buf) return -2;
    struct linux_stat64 *st = (struct linux_stat64 *)stat_buf;
    memset(st, 0, sizeof(*st));
    /* ★ procfs */
    if (ino >= VFS_PROCFS_BASE && ino < VFS_PROCFS_END) {
        uint32_t fid = ino & 0xFF;
        st->st_ino = ino;
        st->st_mode = (fid == 0) ? 0040755 : 0100444;
        st->st_nlink = 1;
        st->st_blksize = 4096;
        st->st_size  = (fid == 0) ? 0 : 4096;
        return 0;
    }
    if (ino & LOGFS_MASK) {
        st->st_ino = ino;
        st->st_nlink = 1;
        st->st_blksize = 4096;
        st->st_blocks = 8;
        if (ino == LOGFS_INO_ROOT) {
            st->st_mode = 0040755;
            st->st_size = 4096;
        } else {
            st->st_mode = 0100444;
            st->st_size = 4096;
        }
        return 0;
    }
    ext2_inode_t inode;
    ext2_read_inode(ino, &inode);
    st->st_dev = 0;
    st->__st_ino = ino;
    st->st_mode = inode.i_mode;
    st->st_nlink = inode.i_links_count;
    st->st_uid = inode.i_uid;
    st->st_gid = inode.i_gid;
    st->st_size = inode.i_size;
    st->st_blksize = 4096;
    st->st_blocks = (inode.i_size + 511) / 512;
    st->st_atime = inode.i_atime;
    st->st_mtime = inode.i_mtime;
    st->st_ctime = inode.i_ctime;
    st->st_ino = ino;
    return 0;
}

/* logfs stat64_path —— 用 vfs_lookup_path */
int vfs_stat64_path(const char *path, void *stat_buf) {
    if (!path || !stat_buf) return -14;
    uint32_t ino = vfs_lookup_path(path);
    if (ino == 0) return -2;
    return vfs_stat64_ino(ino, stat_buf);
}

/* logfs getdents64 —— root 返回 4 个文件名 */
int vfs_getdents64(struct vfs_file *f, void *buf, uint32_t count) {
    if (!f) return -1;
    /* ★ procfs 目录 */
    if (f->ino >= VFS_PROCFS_BASE && f->ino < VFS_PROCFS_END) {
        return procfs_getdents(f, (uint8_t *)buf, count);
    }
    if (f->ino == LOGFS_INO_ROOT) {
        static const struct { const char *name; uint32_t ino; } entries[] = {
            {"sc",      LOGFS_INO_SC},
            {"sched",   LOGFS_INO_SCHED},
            {"fr",      LOGFS_INO_FR},
            {"unknown", LOGFS_INO_UNK},
            {"vfs",     LOGFS_INO_VFS},
            {"mm",      LOGFS_INO_MM},
            {"exec",    LOGFS_INO_EXEC},
        };
        uint8_t *out = (uint8_t *)buf;
        uint32_t written = 0;
        uint32_t idx = f->offset;
        while (idx < 7 && written + 24 <= count) {
            const char *name = entries[idx].name;
            uint32_t nlen = 0;
            while (name[nlen]) nlen++;
            uint32_t reclen = (19 + nlen + 1 + 7) & ~7u;
            if (written + reclen > count) break;
            uint8_t *p = out + written;
            uint64_t v_ino = entries[idx].ino;
            uint64_t v_off = idx + 1;
            uint16_t v_rl = (uint16_t)reclen;
            memcpy(p + 0, &v_ino, 8);
            memcpy(p + 8, &v_off, 8);
            memcpy(p + 16, &v_rl, 2);
            p[18] = 8;
            for (uint32_t i = 0; i < nlen; i++) p[19 + i] = name[i];
            p[19 + nlen] = 0;
            written += reclen;
            idx++;
        }
        f->offset = idx;
        return (int)written;
    }
    /* 原 ext2 逻辑在下面 —— 参见下面的 "keep original" 注释 */
    extern int vfs_getdents64_ext2_impl(struct vfs_file *, void *, uint32_t);
    return vfs_getdents64_ext2_impl(f, buf, count);
}


/* ================== VFS 虚拟设备表 ================== */
#define VFS_VIRTUAL_MAX      32
#define VFS_VIRTUAL_INO_BASE 0x80000010u

static struct vfs_node vfs_virtual_nodes[VFS_VIRTUAL_MAX];
static int vfs_virtual_count = 0;

int vfs_register(const char *path, const struct vfs_ops *ops, void *priv) {
    if (!path || !ops || vfs_virtual_count >= VFS_VIRTUAL_MAX) return -1;
    struct vfs_node *n = &vfs_virtual_nodes[vfs_virtual_count];
    n->ino = VFS_VIRTUAL_INO_BASE + vfs_virtual_count;
    int i = 0;
    while (path[i] && i < 63) { n->path[i] = path[i]; i++; }
    n->path[i] = 0;
    n->ops = ops;
    n->priv = priv;
    vfs_virtual_count++;
    return (int)n->ino;
}

struct vfs_node *vfs_get_node(uint32_t ino) {
    if (ino < VFS_VIRTUAL_INO_BASE) return 0;
    int idx = (int)(ino - VFS_VIRTUAL_INO_BASE);
    if (idx < 0 || idx >= vfs_virtual_count) return 0;
    return &vfs_virtual_nodes[idx];
}

uint32_t vfs_lookup_virtual(const char *path) {
    if (!path) return 0;
    for (int i = 0; i < vfs_virtual_count; i++) {
        if (strcmp(path, vfs_virtual_nodes[i].path) == 0) return vfs_virtual_nodes[i].ino;
    }
    if (path[0]=='/' && path[1]=='p' && path[2]=='r' && path[3]=='o' && path[4]=='c' &&
        (path[5] == 0 || path[5] == '/')) {
        return procfs_lookup(path);
    }
    return 0;
}

int vfs_write(struct vfs_file *f, const void *buf, uint32_t len) {
    if (!f || !buf) return -1;
    /* ★ console 特判 (ino==0 + node==0 的占位) */
    if (f->ino == 0 && f->node == 0) {
        const char *p = (const char *)buf;
        for (uint32_t i = 0; i < len; i++) vga_putc(p[i]);
        return (int)len;
    }
    if (f->node && f->node->ops && f->node->ops->write) {
        int n = f->node->ops->write(f->node, buf, f->offset, len);
        if (n > 0) f->offset += (uint32_t)n;
        return n;
    }
    /* ★ ext2 regular file (not logfs/procfs/virtual) */
    if (f->node == 0 && !(f->ino & LOGFS_MASK) &&
        !(f->ino >= VFS_PROCFS_BASE && f->ino < VFS_PROCFS_END)) {
        extern int ext2_write_file(uint32_t, uint32_t, const void *, uint32_t);
        int n = ext2_write_file(f->ino, f->offset, buf, len);
        if (n > 0) f->offset += (uint32_t)n;
        return n;
    }
    return -38;
}

static int null_read(struct vfs_node *n, void *buf, uint32_t off, uint32_t len) {
    (void)n; (void)buf; (void)off; (void)len;
    return 0;
}
static int null_write(struct vfs_node *n, const void *buf, uint32_t off, uint32_t len) {
    (void)n; (void)buf; (void)off;
    return (int)len;
}
static const struct vfs_ops dev_null_ops = { null_read, null_write };

static int zero_read(struct vfs_node *n, void *buf, uint32_t off, uint32_t len) {
    (void)n; (void)off;
    for (uint32_t i = 0; i < len; i++) ((uint8_t *)buf)[i] = 0;
    return (int)len;
}
static int zero_write(struct vfs_node *n, const void *buf, uint32_t off, uint32_t len) {
    (void)n; (void)buf; (void)off;
    return (int)len;
}
static const struct vfs_ops dev_zero_ops = { zero_read, zero_write };

/* Forward declares — console ops defined later in this file */
static int console_read_op(struct vfs_node *n, void *buf, uint32_t off, uint32_t len);
static int console_write_op(struct vfs_node *n, const void *buf, uint32_t off, uint32_t len);

void vfs_virtual_init(void) {
    /* /dev/tty — currently aliases console (single-tty system).
     * Same read/write as console; ioctl already handles TCGETS/TIOCGWINSZ. */
    static const struct vfs_ops dev_tty_ops = { console_read_op, console_write_op };
    vfs_register("/dev/null", &dev_null_ops, 0);
    vfs_register("/dev/zero", &dev_zero_ops, 0);
    vfs_register("/dev/tty",  &dev_tty_ops,  0);
}


extern void vga_putc(char c);
extern int  keyboard_getchar(void);

/* ---- console：fd 0/1/2 的“伪文件” ---- */
static int console_write_op(struct vfs_node *n, const void *buf, uint32_t off, uint32_t len) {
    (void)n; (void)off;
    for (uint32_t i = 0; i < len; i++) vga_putc(((const char *)buf)[i]);
    return (int)len;
}
static int console_read_op(struct vfs_node *n, void *buf, uint32_t off, uint32_t len) {
    (void)n; (void)off; (void)len;
    extern process_t *current_process;
    while (1) {
        /* ★ B4+B6: 只有 user handler(>1) 的 sig 才 EINTR
         * 排除 job-control sigs (17-22): ash jc init 的 SIGTTOU 不 EINTR
         */
        if (current_process) {
            uint32_t pend = current_process->sig_pending & ~current_process->sig_mask;
            if (pend) {
                uint32_t jc_sigs = (1u<<18)|(1u<<19)|(1u<<20)|(1u<<21)|(1u<<22);  /* B7: 去掉 17 — SIGCHLD 要能 EINTR */
                uint32_t user_pend = pend & ~jc_sigs;
                for (int s = 1; s < 32; s++) {
                    if ((user_pend & (1u << s)) && current_process->sig_handlers[s] > 1) {
                        klog_printf(&klog_sched, "[sig] EINTR read pid=%u sig=%d handler=0x%x\n",
                                    current_process->pid, s, current_process->sig_handlers[s]);
                        return -4;   /* EINTR */
                    }
                }
            }
        }
        int c = keyboard_getchar();
        if (c >= 0) {
            /* ★ B6b: tty ISIG —— Ctrl 字符转信号给前台 pgrp */
            if (c == 0x03) {          /* Ctrl-C → SIGINT(2) */
                extern int g_fg_pgrp;
                extern int do_kill(int, int);
                klog_printf(&klog_sched, "[tty] ^C → SIGINT to pgrp=%d\n", g_fg_pgrp);
                do_kill(g_fg_pgrp, 2);
                continue;
            }
            if (c == 0x1A) {          /* Ctrl-Z → SIGTSTP(20) */
                extern int g_fg_pgrp;
                extern int do_kill(int, int);
                do_kill(g_fg_pgrp, 20);
                continue;
            }
            if (c == 0x1C) {          /* Ctrl-\\ → SIGQUIT(3) */
                extern int g_fg_pgrp;
                extern int do_kill(int, int);
                do_kill(g_fg_pgrp, 3);
                continue;
            }
            ((char *)buf)[0] = (char)c; return 1;
        }
        __asm__ volatile("sti; hlt; cli");
    }
}
static const struct vfs_ops dev_console_ops = { console_read_op, console_write_op };

static struct vfs_node console_node = {
    .ino = 0, .path = "/dev/console",
    .ops = &dev_console_ops, .priv = 0,
};
static struct vfs_file console_file = {
    .ino = 0, .size = 0, .mode = 020666,
    .offset = 0, .flags = 0,
    .node = &console_node,
    .refcount = 1000,
};

struct vfs_file *vfs_console_file(void) { return &console_file; }


/* ================== procfs 实现 ================== */
extern process_t *find_process_by_pid(uint32_t pid);
extern process_t *current_process;

static int _put_str(char *b, int pos, int maxlen, const char *s) {
    while (*s && pos < maxlen) b[pos++] = *s++;
    return pos;
}
static int _put_dec(char *b, int pos, int maxlen, uint32_t v) {
    char t[12]; int tl = 0;
    if (v == 0) t[tl++] = '0';
    while (v > 0) { t[tl++] = (char)('0' + (v % 10)); v /= 10; }
    for (int i = tl - 1; i >= 0 && pos < maxlen; i--) b[pos++] = t[i];
    return pos;
}
static int procfs_build_stat(process_t *p, char *buf, int maxlen) {
    int pos = 0;
    pos = _put_dec(buf, pos, maxlen, p->pid);
    pos = _put_str(buf, pos, maxlen, " (");
    pos = _put_str(buf, pos, maxlen, p->name);
    pos = _put_str(buf, pos, maxlen, ") ");
    char state_c = '?';
    switch (p->state) {
        case 0: case 1: state_c = 'R'; break;
        case 2: state_c = 'S'; break;
        case 3: case 4: state_c = 'Z'; break;
    }
    if (pos < maxlen) buf[pos++] = state_c;
    uint32_t ppid = p->parent ? p->parent->pid : 0;
    pos = _put_str(buf, pos, maxlen, " ");
    pos = _put_dec(buf, pos, maxlen, ppid);
    pos = _put_str(buf, pos, maxlen, " ");
    pos = _put_dec(buf, pos, maxlen, p->pid);
    pos = _put_str(buf, pos, maxlen, " ");
    pos = _put_dec(buf, pos, maxlen, p->pid);
    pos = _put_str(buf, pos, maxlen, " 0 -1 0");    /* f7 tty_nr, f8 tpgid, f9 flags */
    for (int i = 0; i < 8; i++) pos = _put_str(buf, pos, maxlen, " 0"); /* f10-17: minflt cminflt majflt cmajflt utime stime cutime cstime */
    pos = _put_str(buf, pos, maxlen, " 20 0 1 0 0 0 0");  /* f18=priority(20) f19=nice(0) f20=num_threads(1) f21 itrealvalue f22 starttime f23 vsize f24 rss */
    pos = _put_str(buf, pos, maxlen, " 0 0 0 0 0 0");    /* f25-30: rsslim..kstkeip */
    pos = _put_str(buf, pos, maxlen, "\n");
    return pos;
}
static int procfs_build_comm(process_t *p, char *buf, int maxlen) {
    int pos = 0;
    for (int i = 0; p->name[i] && pos < maxlen - 1; i++) buf[pos++] = p->name[i];
    if (pos < maxlen) buf[pos++] = '\n';
    return pos;
}
static int procfs_build_cmdline(process_t *p, char *buf, int maxlen) {
    int pos = 0;
    for (int i = 0; p->name[i] && pos < maxlen - 2; i++) buf[pos++] = p->name[i];
    buf[pos++] = 0;
    return pos;
}

static int procfs_build_status(process_t *p, char *buf, int maxlen) {
    int pos = 0;
    pos = _put_str(buf, pos, maxlen, "Name:\t");
    pos = _put_str(buf, pos, maxlen, p->name);
    pos = _put_str(buf, pos, maxlen, "\nState:\t");
    const char *st = "?";
    switch (p->state) {
        case 0: case 1: st = "R (running)";  break;
        case 2:         st = "S (sleeping)"; break;
        case 3: case 4: st = "Z (zombie)";   break;
    }
    pos = _put_str(buf, pos, maxlen, st);
    pos = _put_str(buf, pos, maxlen, "\nTgid:\t");
    pos = _put_dec(buf, pos, maxlen, p->pid);
    pos = _put_str(buf, pos, maxlen, "\nPid:\t");
    pos = _put_dec(buf, pos, maxlen, p->pid);
    pos = _put_str(buf, pos, maxlen, "\nPPid:\t");
    pos = _put_dec(buf, pos, maxlen, p->parent ? p->parent->pid : 0);
    pos = _put_str(buf, pos, maxlen, "\nUid:\t0\t0\t0\t0\nGid:\t0\t0\t0\t0\nThreads:\t1\n");
    return pos;
}
static uint32_t procfs_lookup(const char *path) {
    if (path[5] == 0 || (path[5] == '/' && path[6] == 0)) return VFS_PROCFS_ROOT_INO;
    if (path[5] != '/') return 0;
    const char *p = path + 6;
    uint32_t pid = 0;
    if (p[0]=='s' && p[1]=='e' && p[2]=='l' && p[3]=='f') {
        if (!current_process) return 0;
        pid = current_process->pid;
        p += 4;
    } else {
        int digits = 0;
        while (*p >= '0' && *p <= '9') {
            pid = pid * 10 + (uint32_t)(*p - '0');
            p++; digits++;
        }
        if (digits == 0) return 0;
    }
    if (!find_process_by_pid(pid)) return 0;
    if (*p == 0) return VFS_PROCFS_BASE | (pid << 8) | 0;
    if (*p != '/') return 0;
    p++;
    if (strcmp(p, "stat")    == 0) return VFS_PROCFS_BASE | (pid << 8) | 1;
    if (strcmp(p, "comm")    == 0) return VFS_PROCFS_BASE | (pid << 8) | 2;
    if (strcmp(p, "cmdline") == 0) return VFS_PROCFS_BASE | (pid << 8) | 3;
    if (strcmp(p, "status")  == 0) return VFS_PROCFS_BASE | (pid << 8) | 4;
    return 0;
}
static int procfs_read(struct vfs_file *f, void *buf, uint32_t len) {
    uint32_t pid = (f->ino >> 8) & 0xFFFF;
    uint32_t fid = f->ino & 0xFF;
    process_t *p = find_process_by_pid(pid);
    if (!p) return -1;
    char tmp[256];
    int tl = 0;
    if (fid == 1) tl = procfs_build_stat(p, tmp, sizeof(tmp));
    else if (fid == 2) tl = procfs_build_comm(p, tmp, sizeof(tmp));
    else if (fid == 3) tl = procfs_build_cmdline(p, tmp, sizeof(tmp));
    else if (fid == 4) tl = procfs_build_status(p, tmp, sizeof(tmp));
    else return -1;
    if (f->offset >= (uint32_t)tl) return 0;
    uint32_t avail = (uint32_t)tl - f->offset;
    uint32_t n = avail < len ? avail : len;
    for (uint32_t i = 0; i < n; i++) ((char *)buf)[i] = tmp[f->offset + i];
    return (int)n;
}


/* ================== procfs getdents64 ================== */
static uint32_t _procfs_fill_dirent(uint8_t *p, uint64_t ino, uint64_t off,
                                    uint8_t dtype, const char *name, uint32_t nlen) {
    uint32_t reclen = (19 + nlen + 1 + 7) & ~7u;
    for (int i = 0; i < 8; i++) { p[i] = (uint8_t)((ino >> (i*8)) & 0xFF); }
    for (int i = 0; i < 8; i++) { p[8+i] = (uint8_t)((off >> (i*8)) & 0xFF); }
    uint16_t rl = (uint16_t)reclen;
    p[16] = (uint8_t)(rl & 0xFF);
    p[17] = (uint8_t)((rl >> 8) & 0xFF);
    p[18] = dtype;
    for (uint32_t i = 0; i < nlen; i++) p[19+i] = name[i];
    p[19+nlen] = 0;
    return reclen;
}

static int procfs_getdents(struct vfs_file *f, uint8_t *out, uint32_t count) {
    uint32_t written = 0;
    uint32_t off = f->offset;

    /* --- /proc 根 --- */
    if (f->ino == VFS_PROCFS_ROOT_INO) {
        /* ① self —— 只返回一次（f_pos=0 时） */
        if (off == 0) {
            uint32_t rl = (19 + 4 + 1 + 7) & ~7u;
            if (written + rl > count) return (int)written;
            _procfs_fill_dirent(out + written,
                                VFS_PROCFS_ROOT_INO, 1 /* next off */,
                                4 /* DT_DIR */, "self", 4);
            written += rl;
            off = 1;
        }
        /* ② pid 目录 —— 从 off 开始按 pid 数值升序扫 */
        while (written + 32 <= count && off <= 0xFFFF) {
            if (!find_process_by_pid(off)) { off++; continue; }
            char name[12]; int n = 0;
            uint32_t v = off;
            if (v == 0) name[n++] = '0';
            else {
                char t[12]; int tl = 0;
                while (v) { t[tl++] = (char)('0' + (v % 10)); v /= 10; }
                while (tl) name[n++] = t[--tl];
            }
            uint32_t rl = (19 + (uint32_t)n + 1 + 7) & ~7u;
            if (written + rl > count) break;
            _procfs_fill_dirent(out + written,
                                VFS_PROCFS_BASE | (off << 8) | 0,
                                off + 1,
                                4 /* DT_DIR */, name, (uint32_t)n);
            written += rl;
            off++;
        }
        f->offset = off;
        return (int)written;
    }

    /* --- /proc/<pid> 目录 (fid == 0) --- */
    uint32_t fid = f->ino & 0xFF;
    if (fid == 0) {
        uint32_t pid = (f->ino >> 8) & 0xFFFF;
        static const char *names[] = {"stat", "comm", "cmdline", "status"};
        static const uint8_t fids[] = {1, 2, 3, 4};
        uint32_t idx = f->offset;
        while (idx < 4 && written + 32 <= count) {
            uint32_t nlen = 0; while (names[idx][nlen]) nlen++;
            uint32_t rl = (19 + nlen + 1 + 7) & ~7u;
            if (written + rl > count) break;
            _procfs_fill_dirent(out + written,
                                VFS_PROCFS_BASE | (pid << 8) | fids[idx],
                                idx + 1,
                                8 /* DT_REG */, names[idx], nlen);
            written += rl;
            idx++;
        }
        f->offset = idx;
        return (int)written;
    }

    /* stat/comm/cmdline/status 是文件 —— getdents 不该来 */
    return -1;
}
