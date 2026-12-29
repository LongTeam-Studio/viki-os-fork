#include "../include/port.h"
#ifndef KLOG_MIRROR_VGA
#define KLOG_MIRROR_VGA    0      /* 0 = 不往 VGA 屏 mirror */
#endif
#ifndef KLOG_MIRROR_SERIAL
#define KLOG_MIRROR_SERIAL 1      /* 1 = 往串口 mirror (boot.log 能看) */
#endif


#include "../include/vga.h"
#include "../include/klog.h"
#include <stdarg.h>

struct klog_ring klog_sc;
struct klog_ring klog_sched;
struct klog_ring klog_fr;
struct klog_ring klog_unk;
struct klog_ring klog_vfs;
struct klog_ring klog_mm;
struct klog_ring klog_exec;

void klog_init(void) {
    klog_sc.head    = klog_sc.total    = 0;
    klog_sched.head = klog_sched.total = 0;
    klog_fr.head    = klog_fr.total    = 0;
    klog_unk.head   = klog_unk.total   = 0;
}

void klog_write(struct klog_ring *log, const char *s, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        log->buf[log->head] = s[i];
        log->head = (log->head + 1) % KLOG_RING_SIZE;
        if (log->total < KLOG_RING_SIZE) log->total++;
    }
}

static char *k_emit(char *p, char *end, char c) {
    if (p < end - 1) *p++ = c;
    return p;
}

static char *k_emit_u(char *p, char *end, uint32_t v, int base) {
    char tmp[16]; int n = 0;
    const char *digits = "0123456789abcdef";
    if (v == 0) tmp[n++] = '0';
    else while (v) { tmp[n++] = digits[v % base]; v /= base; }
    for (int i = n - 1; i >= 0; i--) p = k_emit(p, end, tmp[i]);
    return p;
}

int klog_printf(struct klog_ring *log, const char *fmt, ...) {
    char tmp[256];
    char *p = tmp;
    char *end = tmp + sizeof(tmp);
    va_list ap;
    va_start(ap, fmt);
    while (*fmt) {
        if (*fmt == '%') {
            fmt++;
            if (*fmt == 'u') {
                p = k_emit_u(p, end, va_arg(ap, uint32_t), 10);
            } else if (*fmt == 'd') {
                int32_t v = va_arg(ap, int32_t);
                if (v < 0) { p = k_emit(p, end, '-'); v = -v; }
                p = k_emit_u(p, end, (uint32_t)v, 10);
            } else if (*fmt == 'x') {
                p = k_emit_u(p, end, va_arg(ap, uint32_t), 16);
            } else if (*fmt == 's') {
                const char *s = va_arg(ap, const char *);
                if (!s) s = "(null)";
                while (*s) p = k_emit(p, end, *s++);
            } else if (*fmt == 'c') {
                p = k_emit(p, end, (char)va_arg(ap, int));
            } else if (*fmt == '%') {
                p = k_emit(p, end, '%');
            }
            fmt++;
        } else {
            p = k_emit(p, end, *fmt++);
        }
    }
    *p = 0;
    va_end(ap);
    uint32_t len = (uint32_t)(p - tmp);
    klog_write(log, tmp, len);
#if KLOG_MIRROR_VGA
    for (uint32_t i = 0; i < len; i++) vga_putc(tmp[i]);
#endif
#if KLOG_MIRROR_SERIAL
    for (uint32_t i = 0; i < len; i++) serial_putc(tmp[i]);
#endif
    return (int)len;
}

int klog_read(struct klog_ring *log, uint32_t offset, char *out, uint32_t len) {
    uint32_t avail = log->total;
    if (offset >= avail) return 0;
    if (offset + len > avail) len = avail - offset;
    uint32_t data_start = (log->total < KLOG_RING_SIZE) ? 0 : log->head;
    uint32_t idx = (data_start + offset) % KLOG_RING_SIZE;
    for (uint32_t i = 0; i < len; i++)
        out[i] = log->buf[(idx + i) % KLOG_RING_SIZE];
    return (int)len;
}
