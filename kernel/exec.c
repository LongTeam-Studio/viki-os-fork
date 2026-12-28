/* kernel/exec.c —— execve 泛化版
 *  - 任意 ELF 都能加载
 *  - unmap 当前用户页（保留栈区）
 *  - 按 PT_LOAD 分配 + map + 拷数据（bss 清零）
 */

#include "../include/exec.h"
#include "../include/port.h"
#include "../include/vfs.h"
#include "../include/ext2.h"
#include "../include/kmalloc.h"
#include "../include/mmu.h"
#include "../include/pmm.h"
#include "../include/process.h"

#define USER_STACK_BASE 0x0F000000u
#define USER_STACK_SIZE 0x8000u
#define STACK_TOP       (USER_STACK_BASE + USER_STACK_SIZE)

/* 遍历当前 PD 的 user PDE (4..767)，跳过栈 PDE 60 (0x0F000000>>22) */
static void unmap_user_pages(void) {
    uint32_t *pd = (uint32_t *)PD_VADDR;
    for (uint32_t pde_i = 16; pde_i < 768; pde_i++) {
        if (pde_i == 60) continue;                 /* 栈区保留 */
        uint32_t pde = pd[pde_i];
        if (!(pde & PAGE_PRESENT)) continue;
        uint32_t *pt = (uint32_t *)PT_VADDR(pde_i);
        for (uint32_t pte_i = 0; pte_i < 1024; pte_i++) {
            uint32_t pte = pt[pte_i];
            if (pte & PAGE_PRESENT) {
                pmm_free_page((void *)(pte & PAGE_ADDR_MASK));
                pt[pte_i] = 0;
            }
        }
    }
    __asm__ volatile("mov %%cr3, %%eax\n\tmov %%eax, %%cr3" ::: "eax", "memory");
}

static int load_elf_new(uint32_t ino, uint32_t *out_entry,
                        uint32_t *out_phdr_vaddr, uint16_t *out_phnum,
                        uint32_t *out_brk_end) {
    uint8_t hdr[64];
    if (ext2_read_range(ino, 0, hdr, 64) < 0) return -5;
    if (hdr[0] != 0x7f || hdr[1] != 'E' || hdr[2] != 'L' || hdr[3] != 'F')
        return -8;
    if (*(uint16_t *)(hdr + 16) != 2) return -8;    /* ET_EXEC only */
    if (*(uint16_t *)(hdr + 18) != 3) return -8;    /* EM_386 only */

    uint32_t entry   = *(uint32_t *)(hdr + 24);
    uint32_t phoff   = *(uint32_t *)(hdr + 28);
    uint16_t phentsz = *(uint16_t *)(hdr + 42);
    uint16_t phnum   = *(uint16_t *)(hdr + 44);
    if (phentsz != 32) return -8;

    unmap_user_pages();

    uint32_t phdr_vaddr = 0;
    uint8_t ph[32];
    for (int i = 0; i < phnum; i++) {
        if (ext2_read_range(ino, phoff + i * 32, ph, 32) < 0) return -5;
        uint32_t p_type   = *(uint32_t *)(ph + 0);
        uint32_t p_offset = *(uint32_t *)(ph + 4);
        uint32_t p_vaddr  = *(uint32_t *)(ph + 8);
        uint32_t p_filesz = *(uint32_t *)(ph + 16);
        uint32_t p_memsz  = *(uint32_t *)(ph + 20);

        if (p_type == 6) { phdr_vaddr = p_vaddr; continue; }   /* PT_PHDR */
        if (p_type != 1 || p_memsz == 0) continue;             /* PT_LOAD */

        uint32_t pg_flags = PAGE_PRESENT | PAGE_USER | PAGE_RW;

        uint32_t va_start = p_vaddr & ~0xFFFu;
        uint32_t va_end   = (p_vaddr + p_memsz + 0xFFFu) & ~0xFFFu;

        for (uint32_t va = va_start; va < va_end; va += 4096) {
            void *phys = pmm_alloc_page();
            if (!phys) return -12;
            uint8_t *pp = (uint8_t *)phys;
            for (int k = 0; k < 4096; k++) pp[k] = 0;
            vmm_map_page(va, (uint32_t)phys, pg_flags);

            uint32_t read_lo = (va > p_vaddr) ? va : p_vaddr;
            uint32_t read_hi_f = p_vaddr + p_filesz;
            uint32_t read_hi = ((va + 4096) < read_hi_f) ? (va + 4096) : read_hi_f;
            if (read_lo < read_hi) {
                uint32_t len  = read_hi - read_lo;
                uint32_t foff = p_offset + (read_lo - p_vaddr);
                ext2_read_range(ino, foff, (uint8_t *)read_lo, len);
            }
        }
    }

    if (!phdr_vaddr) {   /* 从第一 PT_LOAD 推 */
        for (int i = 0; i < phnum; i++) {
            if (ext2_read_range(ino, phoff + i * 32, ph, 32) < 0) break;
            if (*(uint32_t *)(ph + 0) == 1) {
                uint32_t p_offset = *(uint32_t *)(ph + 4);
                uint32_t p_vaddr  = *(uint32_t *)(ph + 8);
                phdr_vaddr = p_vaddr + (phoff - p_offset);
                break;
            }
        }
    }

    /* ★ brk_end = max(va_end) over PT_LOADs */
    {
        uint32_t _be = 0;
        for (int i = 0; i < phnum; i++) {
            if (ext2_read_range(ino, phoff + i * 32, ph, 32) < 0) break;
            if (*(uint32_t *)(ph + 0) != 1) continue;
            uint32_t p_vaddr  = *(uint32_t *)(ph + 8);
            uint32_t p_memsz  = *(uint32_t *)(ph + 20);
            uint32_t va_end   = (p_vaddr + p_memsz + 0xFFFu) & ~0xFFFu;
            if (va_end > _be) _be = va_end;
        }
        *out_brk_end = _be;
    }

    *out_entry = entry;
    *out_phdr_vaddr = phdr_vaddr;
    *out_phnum = phnum;
    return 0;
}

static int copy_user_strings(char *const *u_arr, char **k_arr, int max) {
    if (!u_arr) { k_arr[0] = 0; return 0; }
    int i = 0;
    while (i < max - 1) {
        char *us = u_arr[i];
        if (!us) break;
        uint32_t len = 0;
        while (len < 512 && us[len]) len++;
        char *ks = (char *)kmalloc(len + 1);
        if (!ks) break;
        for (uint32_t j = 0; j < len; j++) ks[j] = us[j];
        ks[len] = 0;
        k_arr[i] = ks;
        i++;
    }
    k_arr[i] = 0;
    return i;
}

static int fast_elf_info(uint32_t ino, uint32_t *out_entry,
                         uint32_t *out_phdr_vaddr, uint16_t *out_phnum,
                         uint32_t *out_brk_end) {
    uint8_t hdr[64];
    if (ext2_read_range(ino, 0, hdr, 64) < 0) return -5;
    if (hdr[0] != 0x7f || hdr[1] != 'E' || hdr[2] != 'L' || hdr[3] != 'F') return -8;
    *out_entry = *(uint32_t *)(hdr + 24);
    uint32_t phoff = *(uint32_t *)(hdr + 28);
    *out_phnum = *(uint16_t *)(hdr + 44);
    uint32_t phdr_vaddr = 0;
    uint32_t brk_end = 0;
    uint8_t ph[32];
    for (int i = 0; i < *out_phnum; i++) {
        if (ext2_read_range(ino, phoff + i * 32, ph, 32) < 0) return -5;
        uint32_t pt = *(uint32_t *)(ph + 0);
        if (pt == 6) phdr_vaddr = *(uint32_t *)(ph + 8);
        if (pt == 1) {
            uint32_t va_end = (*(uint32_t *)(ph + 8) + *(uint32_t *)(ph + 20) + 0xFFFu) & ~0xFFFu;
            if (va_end > brk_end) brk_end = va_end;
        }
    }
    if (!phdr_vaddr) {
        for (int i = 0; i < *out_phnum; i++) {
            if (ext2_read_range(ino, phoff + i * 32, ph, 32) < 0) break;
            if (*(uint32_t *)(ph + 0) == 1) {
                phdr_vaddr = *(uint32_t *)(ph + 8) + (phoff - *(uint32_t *)(ph + 4));
                break;
            }
        }
    }
    *out_phdr_vaddr = phdr_vaddr;
    *out_brk_end = brk_end;
    return 0;
}

int do_execve(const char *filename, char *const *u_argv, char *const *u_envp,
              uint32_t *out_eip, uint32_t *out_esp) {
    if (!filename) return -14;
    uint32_t ino = vfs_lookup_path(filename);
    if (ino == 0) return -2;

    /* ★ Copy argv/envp BEFORE load_elf_new — unmap 会清掉 user 页 */
    char *k_argv[8]; char *k_envp[8];
    int argc = copy_user_strings(u_argv, k_argv, 8);
    int envc = copy_user_strings(u_envp, k_envp, 8);

    /* ★ 提前保存 basename —— load_elf_new 会 unmap user pages，之后 filename 不能再读 */
    char kname[32];
    {
        const char *_bn = filename;
        for (const char *_p = filename; *_p; _p++) {
            if (*_p == '/') _bn = _p + 1;
        }
        int _i = 0;
        while (_bn[_i] && _i < 31) { kname[_i] = _bn[_i]; _i++; }
        kname[_i] = 0;
    }

    uint32_t entry, phdr_vaddr;
    uint16_t phnum;
    uint32_t brk_end = 0;
    int r;

    /* ★ 缓存命中 —— 当前 PD 已是同 inode ELF，跳过 2.3MB 读盘 */
    if (0 && current_process && current_process->exe_ino == ino) {
        r = fast_elf_info(ino, &entry, &phdr_vaddr, &phnum, &brk_end);
        if (r == 0) {
            serial_putc('c'); serial_putc('a'); serial_putc('c'); serial_putc('h'); serial_putc('e'); serial_putc(' ');
        }
    } else {
        r = load_elf_new(ino, &entry, &phdr_vaddr, &phnum, &brk_end);
        if (r == 0 && current_process) current_process->exe_ino = ino;
    }
    if (r < 0) return r;

    /* ★ Reset user_brk to end of BSS */
    extern void set_user_brk(uint32_t v);
    set_user_brk(brk_end);

    /* ★ 更新进程名 —— 用提前保存的 kname（避免 unmap 后读用户指针） */
    {
        int _i = 0;
        while (kname[_i] && _i < 31) { current_process->name[_i] = kname[_i]; _i++; }
        current_process->name[_i] = 0;
    }

    if (argc == 0) {
        uint32_t l = 0; while (kname[l]) l++;
        char *ks = (char *)kmalloc(l + 1);
        for (uint32_t i = 0; i < l; i++) ks[i] = kname[i];
        ks[l] = 0;
        k_argv[0] = ks; k_argv[1] = 0;
        argc = 1;
    }
    if (envc == 0) {
        char *ks = (char *)kmalloc(10);
        const char *p = "PATH=/bin";
        for (int i = 0; i < 10; i++) ks[i] = p[i];
        k_envp[0] = ks; k_envp[1] = 0;
        envc = 1;
    }

    uint32_t str_bytes = 0;
    for (int i = 0; i < argc; i++) { uint32_t l = 0; while (k_argv[i][l]) l++; str_bytes += l + 1; }
    for (int i = 0; i < envc; i++) { uint32_t l = 0; while (k_envp[i][l]) l++; str_bytes += l + 1; }

    uint32_t str_base  = (STACK_TOP - str_bytes) & ~3u;
    uint32_t rand_addr = (str_base - 16) & ~3u;
    for (int i = 0; i < 16; i++)
        ((uint8_t *)rand_addr)[i] = (uint8_t)(0x5a ^ (i * 37));

    uint32_t cur = str_base;
    uint32_t argv_ptrs[8], envp_ptrs[8];
    for (int i = 0; i < argc; i++) {
        int l = 0; while (k_argv[i][l]) l++;
        char *dst = (char *)cur;
        for (int j = 0; j < l; j++) dst[j] = k_argv[i][j];
        dst[l] = 0;
        argv_ptrs[i] = cur;
        cur += l + 1;
    }
    for (int i = 0; i < envc; i++) {
        int l = 0; while (k_envp[i][l]) l++;
        char *dst = (char *)cur;
        for (int j = 0; j < l; j++) dst[j] = k_envp[i][j];
        dst[l] = 0;
        envp_ptrs[i] = cur;
        cur += l + 1;
    }

    uint32_t s = str_base;
    #define PUSH32(v) (s -= 4, *(uint32_t *)s = (uint32_t)(v))

    PUSH32(rand_addr); PUSH32(25);      /* AT_RANDOM */
    PUSH32(100); PUSH32(17);            /* AT_CLKTCK */
    PUSH32(0); PUSH32(8);               /* AT_FLAGS */
    PUSH32(0); PUSH32(7);               /* AT_BASE */
    PUSH32(0); PUSH32(32);              /* AT_SYSINFO */
    PUSH32(0);  PUSH32(0);              /* AT_NULL */
    PUSH32(0);  PUSH32(23);             /* AT_SECURE */
    PUSH32(0);  PUSH32(16);             /* AT_HWCAP */
    PUSH32(0);  PUSH32(14);             /* AT_EGID */
    PUSH32(0);  PUSH32(13);             /* AT_GID */
    PUSH32(0);  PUSH32(12);             /* AT_EUID */
    PUSH32(0);  PUSH32(11);             /* AT_UID */
    PUSH32(entry); PUSH32(9);           /* AT_ENTRY */
    PUSH32(phnum); PUSH32(5);           /* AT_PHNUM */
    PUSH32(32); PUSH32(4);              /* AT_PHENT */
    PUSH32(phdr_vaddr); PUSH32(3);      /* AT_PHDR */
    PUSH32(4096); PUSH32(6);            /* AT_PAGESZ */

    PUSH32(0);
    for (int i = envc - 1; i >= 0; i--) PUSH32(envp_ptrs[i]);
    PUSH32(0);
    for (int i = argc - 1; i >= 0; i--) PUSH32(argv_ptrs[i]);
    PUSH32(argc);

    #undef PUSH32

    *out_eip = entry;
    *out_esp = s;
    return 0;
}
