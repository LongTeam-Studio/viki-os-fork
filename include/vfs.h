#ifndef VFS_H
#define VFS_H
#include <stdint.h>

#define VFS_MAX_FD    32
#define VFS_FD_STDIN  0
#define VFS_FD_STDOUT 1
#define VFS_FD_STDERR 2
#define VFS_FD_FIRST  3

struct vfs_node;

struct vfs_file {
    uint32_t ino;
    uint32_t size;
    uint32_t mode;
    uint32_t offset;
    uint32_t flags;
    struct vfs_node *node;
    int refcount;            /* ★ dup/dup2/fcntl 共享 */
};

struct vfs_file *vfs_open(const char *path, int flags);
struct vfs_file *vfs_get_console(void);
void vfs_close(struct vfs_file *f);
int  vfs_read(struct vfs_file *f, void *buf, uint32_t len);
int  vfs_lseek(struct vfs_file *f, int32_t off, int whence);


/* Linux i386 stat64 — 96 字节，packed 保证 no padding */
struct linux_stat64 {
    uint64_t st_dev;
    uint8_t  __pad0[4];
    uint32_t __st_ino;
    uint32_t st_mode;
    uint32_t st_nlink;
    uint32_t st_uid;
    uint32_t st_gid;
    uint64_t st_rdev;
    uint8_t  __pad3[4];
    int64_t  st_size;
    uint32_t st_blksize;
    uint64_t st_blocks;
    uint32_t st_atime;
    uint32_t st_atime_nsec;
    uint32_t st_mtime;
    uint32_t st_mtime_nsec;
    uint32_t st_ctime;
    uint32_t st_ctime_nsec;
    uint64_t st_ino;
} __attribute__((packed));

/* Linux statx — 256 字节（用于 statx(383)） */
struct statx_timestamp {
    int64_t  tv_sec;
    uint32_t tv_nsec;
    int32_t  __reserved;
};

struct linux_statx {
    uint32_t stx_mask;
    uint32_t stx_blksize;
    uint64_t stx_attributes;
    uint32_t stx_nlink;
    uint32_t stx_uid;
    uint32_t stx_gid;
    uint16_t stx_mode;              /* ← S_ISDIR 判这里 */
    uint16_t __spare0[1];
    uint64_t stx_ino;
    uint64_t stx_size;
    uint64_t stx_blocks;
    uint64_t stx_attributes_mask;
    struct statx_timestamp stx_atime;
    struct statx_timestamp stx_btime;
    struct statx_timestamp stx_ctime;
    struct statx_timestamp stx_mtime;
    uint32_t stx_rdev_major;
    uint32_t stx_rdev_minor;
    uint32_t stx_dev_major;
    uint32_t stx_dev_minor;
    uint64_t stx_mnt_id;
    uint32_t stx_dio_mem_align;
    uint32_t stx_dio_offset_align;
    uint64_t __spare3[12];
};

int vfs_getdents64(struct vfs_file *f, void *buf, uint32_t len);
int vfs_stat64_ino(uint32_t ino, void *stat_buf);
int vfs_stat64_path(const char *path, void *stat_buf);


uint32_t vfs_lookup_path(const char *path);


struct vfs_ops {
    int (*read )(struct vfs_node *n, void *buf, uint32_t off, uint32_t len);
    int (*write)(struct vfs_node *n, const void *buf, uint32_t off, uint32_t len);
};
struct vfs_node {
    uint32_t ino;
    char path[64];
    const struct vfs_ops *ops;
    void *priv;
};

int vfs_register(const char *path, const struct vfs_ops *ops, void *priv);
struct vfs_node *vfs_get_node(uint32_t ino);
uint32_t vfs_lookup_virtual(const char *path);
void vfs_virtual_init(void);
int vfs_write(struct vfs_file *f, const void *buf, uint32_t len);


struct vfs_file *vfs_console_file(void);

#endif
