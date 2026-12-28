#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) *d++ = *s++;
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    while (n--) *d++ = (uint8_t)c;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d < s) {
        while (n--) *d++ = *s++;
    } else {
        d += n; s += n;
        while (n--) *--d = *--s;
    }
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *x = a, *y = b;
    while (n--) {
        if (*x != *y) return *x - *y;
        x++; y++;
    }
    return 0;
}

size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

char *strcpy(char *dst, const char *src) {
    char *d = dst;
    while ((*d++ = *src++));
    return dst;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}


int vsnprintf(char *buf, uint32_t size, const char *fmt, va_list ap) {
    uint32_t pos = 0;
    if (size == 0) return 0;
    for (const char *p = fmt; *p && pos < size - 1; p++) {
        if (*p != '%') { buf[pos++] = *p; continue; }
        p++;
        if (*p == 0) break;
        while (*p >= '0' && *p <= '9') p++;
        switch (*p) {
            case 's': {
                const char *s = va_arg(ap, const char *);
                if (!s) s = "(null)";
                while (*s && pos < size - 1) buf[pos++] = *s++;
                break;
            }
            case 'x': {
                uint32_t v = va_arg(ap, uint32_t);
                char t[12]; int tl = 0;
                if (v == 0) t[tl++] = '0';
                while (v) { t[tl++] = "0123456789abcdef"[v & 0xF]; v >>= 4; }
                while (tl > 0 && pos < size - 1) buf[pos++] = t[--tl];
                break;
            }
            case 'd': case 'u': {
                int32_t v = va_arg(ap, int32_t);
                uint32_t uv;
                if (*p == 'd' && v < 0) {
                    if (pos < size - 1) buf[pos++] = '-';
                    uv = (uint32_t)(-v);
                } else uv = (uint32_t)v;
                char t[12]; int tl = 0;
                if (uv == 0) t[tl++] = '0';
                while (uv) { t[tl++] = (char)('0' + (uv % 10)); uv /= 10; }
                while (tl > 0 && pos < size - 1) buf[pos++] = t[--tl];
                break;
            }
            case 'c': {
                char c = (char)va_arg(ap, int);
                if (pos < size - 1) buf[pos++] = c;
                break;
            }
            case '%':
                if (pos < size - 1) buf[pos++] = '%';
                break;
            default:
                if (pos < size - 1) buf[pos++] = '%';
                if (pos < size - 1) buf[pos++] = *p;
                break;
        }
    }
    buf[pos] = 0;
    return (int)pos;
}
