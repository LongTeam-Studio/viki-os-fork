#ifndef EXEC_H
#define EXEC_H
#include <stdint.h>

int do_execve(const char *filename,
              char *const *argv,
              char *const *envp,
              uint32_t *out_eip,
              uint32_t *out_esp);

#endif
