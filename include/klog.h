#ifndef KLOG_H
#define KLOG_H
#include <stdint.h>

#define KLOG_RING_SIZE  8192

struct klog_ring {
    char     buf[KLOG_RING_SIZE];
    uint32_t head;    /* 下一个写入位置 */
    uint32_t total;   /* 累计写入字节数（用于 avail 判定） */
};

extern struct klog_ring klog_sc;
extern struct klog_ring klog_sched;
extern struct klog_ring klog_fr;
extern struct klog_ring klog_unk;
extern struct klog_ring klog_vfs;
extern struct klog_ring klog_mm;
extern struct klog_ring klog_exec;

void klog_init(void);
void klog_write(struct klog_ring *log, const char *s, uint32_t n);
int  klog_printf(struct klog_ring *log, const char *fmt, ...);
int  klog_read(struct klog_ring *log, uint32_t offset, char *out, uint32_t len);

#endif
