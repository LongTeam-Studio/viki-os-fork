#include "../include/elf.h"
#include "../include/vga.h"

void elf_dump(const uint8_t *data, uint32_t size) {
    const elf32_ehdr_t *eh;
    const elf32_phdr_t *ph;
    uint32_t i;

    if (size < sizeof(elf32_ehdr_t)) {
        vga_printf("ELF: too small (%u bytes)\n", size);
        return;
    }

    eh = (const elf32_ehdr_t *)data;

    if (*(const uint32_t *)eh->e_ident != ELF_MAGIC) {
        vga_printf("ELF: bad magic 0x%x\n", *(const uint32_t *)eh->e_ident);
        return;
    }
    if (eh->e_ident[4] != ELFCLASS32) {
        vga_printf("ELF: not 32-bit (class=%u)\n", eh->e_ident[4]);
        return;
    }
    if (eh->e_ident[5] != ELFDATA2LSB) {
        vga_printf("ELF: not little-endian\n");
        return;
    }
    if (eh->e_type != ET_EXEC) {
        vga_printf("ELF: not EXEC (type=%u)\n", eh->e_type);
        return;
    }
    if (eh->e_machine != EM_386) {
        vga_printf("ELF: not i386 (machine=%u)\n", eh->e_machine);
        return;
    }

    vga_printf("ELF: valid i386 executable\n");
    vga_printf("  entry=0x%x  phoff=0x%x  phnum=%u\n",
               eh->e_entry, eh->e_phoff, eh->e_phnum);

    if (eh->e_phentsize != sizeof(elf32_phdr_t)) {
        vga_printf("ELF: bad phentsize %u (expected %u)\n",
                   eh->e_phentsize, (uint32_t)sizeof(elf32_phdr_t));
        return;
    }

    ph = (const elf32_phdr_t *)(data + eh->e_phoff);
    for (i = 0; i < eh->e_phnum; i++) {
        if ((const uint8_t *)(ph + i) + sizeof(elf32_phdr_t) > data + size) {
            vga_printf("ELF: phdr %u out of bounds\n", i);
            break;
        }
        if (ph[i].p_type == PT_LOAD) {
            char fb[4];
            int fi = 0;
            if (ph[i].p_flags & PF_R) fb[fi++] = 'R';
            if (ph[i].p_flags & PF_W) fb[fi++] = 'W';
            if (ph[i].p_flags & PF_X) fb[fi++] = 'X';
            fb[fi] = 0;
            vga_printf("  LOAD[%u] vaddr=0x%x off=0x%x filesz=0x%x memsz=0x%x [%s]\n",
                       i, ph[i].p_vaddr, ph[i].p_offset,
                       ph[i].p_filesz, ph[i].p_memsz, fb);
        }
    }
}

#include "../include/mmu.h"
#include "../include/pmm.h"

int elf_load(const uint8_t *data, uint32_t size, uint32_t *entry_out) {
    const elf32_ehdr_t *eh;
    const elf32_phdr_t *ph;
    uint32_t i, j;
    uint32_t ph_table_end;
    uint32_t base = 0;
    int is_dyn = 0;

    const uint32_t ELF_USER_MIN = 0x00100000u;
    const uint32_t ELF_USER_MAX = 0xC0000000u;

    if (size < sizeof(elf32_ehdr_t)) return -1;
    eh = (const elf32_ehdr_t *)data;
    if (*(const uint32_t *)eh->e_ident != ELF_MAGIC) return -1;
    if (eh->e_ident[4] != ELFCLASS32 || eh->e_ident[5] != ELFDATA2LSB) return -1;
    if (eh->e_type != ET_EXEC && eh->e_type != ET_DYN) return -1;
    if (eh->e_machine != EM_386) return -1;
    if (eh->e_phentsize != sizeof(elf32_phdr_t)) return -1;

    /* 1. PHDR table 必须完整落在文件内 */
    ph_table_end = eh->e_phoff + (uint32_t)eh->e_phnum * eh->e_phentsize;
    if (eh->e_phoff > size || ph_table_end > size || ph_table_end < eh->e_phoff) {
        vga_printf("elf_load: PHDR table OOB (phoff=%u phnum=%u size=%u)\n",
                   eh->e_phoff, eh->e_phnum, size);
        return -1;
    }

    ph = (const elf32_phdr_t *)(data + eh->e_phoff);
    is_dyn = (eh->e_type == ET_DYN);

    /* ★ ET_DYN: base 由 min PT_LOAD vaddr 决定 */
    if (is_dyn) {
        uint32_t min_vaddr = 0xFFFFFFFFu;
        for (i = 0; i < eh->e_phnum; i++) {
            if (ph[i].p_type == PT_LOAD && ph[i].p_memsz > 0) {
                if (ph[i].p_vaddr < min_vaddr) min_vaddr = ph[i].p_vaddr;
            }
        }
        if (min_vaddr == 0xFFFFFFFFu || min_vaddr >= 0x08048000u) {
            vga_printf("elf_load: ET_DYN min_vaddr=0x%x bad\n", min_vaddr);
            return -1;
        }
        base = 0x08048000u - (min_vaddr & 0xFFFFF000u);
    }

    /* ★ PT_INTERP — Phase 1 拒（无 ld.so） */
    for (i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type == PT_INTERP) {
            vga_printf("elf_load: PT_INTERP (ld.so) not supported yet\n");
            return -1;
        }
    }

    /* 2. entry 范围检查（含 base） */
    {
        uint32_t entry_real = eh->e_entry + base;
        if (entry_real < ELF_USER_MIN || entry_real >= ELF_USER_MAX) {
            vga_printf("elf_load: entry 0x%x out of user range\n", entry_real);
            return -1;
        }
    }

    for (i = 0; i < eh->e_phnum; i++) {
        uint32_t vstart, vend, page, copied;
        uint32_t seg_end;
        uint32_t vaddr_real;

        if (ph[i].p_type != PT_LOAD) continue;
        if (ph[i].p_memsz == 0) continue;

        /* 3. p_filesz <= p_memsz */
        if (ph[i].p_filesz > ph[i].p_memsz) {
            vga_printf("elf_load: PT_LOAD[%u] filesz(%u) > memsz(%u)\n",
                       i, ph[i].p_filesz, ph[i].p_memsz);
            return -1;
        }
        /* 4. 数据区在文件内 */
        if (ph[i].p_offset > size ||
            ph[i].p_filesz > size - ph[i].p_offset) {
            vga_printf("elf_load: PT_LOAD[%u] file data OOB\n", i);
            return -1;
        }

        vaddr_real = ph[i].p_vaddr + base;

        /* 5. vaddr 范围 */
        if (vaddr_real < ELF_USER_MIN || vaddr_real >= ELF_USER_MAX) {
            vga_printf("elf_load: PT_LOAD[%u] vaddr 0x%x out of user range\n",
                       i, vaddr_real);
            return -1;
        }
        seg_end = vaddr_real + ph[i].p_memsz;
        if (seg_end < vaddr_real || seg_end > ELF_USER_MAX) {
            vga_printf("elf_load: PT_LOAD[%u] vaddr+memsz overflow\n", i);
            return -1;
        }

        vstart = vaddr_real & 0xFFFFF000u;
        vend   = (seg_end + 0xFFFu) & 0xFFFFF000u;
        vga_printf("elf_load: PT_LOAD[%u] vaddr=0x%x memsz=0x%x pages 0x%x..0x%x\n",
                   i, vaddr_real, ph[i].p_memsz, vstart, vend);

        for (page = vstart; page < vend; page += PAGE_SIZE) {
            void *phys = pmm_alloc_page();
            if (!phys) { vga_printf("elf_load: OOM\n"); return -1; }
            vmm_map_page(page, (uint32_t)phys, PAGE_PRESENT | PAGE_RW | PAGE_USER);
            for (j = 0; j < PAGE_SIZE; j++) *(uint8_t *)(page + j) = 0;
        }

        for (copied = 0; copied < ph[i].p_filesz; copied++)
            *(uint8_t *)(vaddr_real + copied) = data[ph[i].p_offset + copied];
    }

    /* ★ Phase 1 ET_DYN: dynamic relocations（只处理 R_386_RELATIVE） */
    if (is_dyn) {
        uint32_t dyn_va = 0, dyn_size = 0;
        for (i = 0; i < eh->e_phnum; i++) {
            if (ph[i].p_type == PT_DYNAMIC) {
                dyn_va = ph[i].p_vaddr + base;
                dyn_size = ph[i].p_memsz;
                break;
            }
        }
        if (dyn_va != 0 && dyn_size >= sizeof(elf32_dyn_t)) {
            elf32_dyn_t *dyn = (elf32_dyn_t *)dyn_va;
            uint32_t n = dyn_size / sizeof(elf32_dyn_t);
            uint32_t dt_rel = 0, dt_relsz = 0;
            int has_needed = 0;
            for (i = 0; i < n; i++) {
                if (dyn[i].d_tag == DT_NULL) break;
                if (dyn[i].d_tag == DT_NEEDED) has_needed = 1;
                else if (dyn[i].d_tag == DT_REL)   dt_rel   = dyn[i].d_val;
                else if (dyn[i].d_tag == DT_RELSZ) dt_relsz = dyn[i].d_val;
            }
            if (has_needed) {
                vga_printf("elf_load: DT_NEEDED (shared libs) unsupported\n");
                return -1;
            }
            if (dt_rel && dt_relsz >= sizeof(elf32_rel_t)) {
                uint32_t cnt = dt_relsz / sizeof(elf32_rel_t);
                elf32_rel_t *rels = (elf32_rel_t *)(base + dt_rel);
                for (i = 0; i < cnt; i++) {
                    uint32_t type = rels[i].r_info & 0xFFu;
                    if (type == R_386_RELATIVE) {
                        uint32_t *loc = (uint32_t *)(base + rels[i].r_offset);
                        *loc += base;
                    }
                }
            }
        }
    }

    *entry_out = eh->e_entry + base;
    vga_printf("elf_load: OK entry=0x%x (base=0x%x type=%s)\n",
               eh->e_entry + base, base, is_dyn ? "DYN" : "EXEC");
    return 0;
}
