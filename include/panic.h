#ifndef PANIC_H
#define PANIC_H

/* panic / oops 都是不可恢复 → 永不返回
 *   panic —— 内核主动报致命错误
 *   oops  —— 异常/意外触发的"内核 bug"（Linux 语义里尝试继续；我们没进程隔离 → 也 halt）
 */
void panic(const char *fmt, ...) __attribute__((noreturn));
void oops (const char *fmt, ...) __attribute__((noreturn));
void warn (const char *fmt, ...);

#define BUG_ON(cond) do { \
    if (cond) panic("BUG at %s:%d: %s", __FILE__, __LINE__, #cond); \
} while (0)

#define PANIC_IF(cond, ...) do { \
    if (cond) panic(__VA_ARGS__); \
} while (0)

#define WARN_ON(cond) do { \
    if (cond) warn("WARN at %s:%d: %s", __FILE__, __LINE__, #cond); \
} while (0)

#endif
