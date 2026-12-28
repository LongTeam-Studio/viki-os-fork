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

    /* 用户 ELF 可加载的虚拟地址范围（避开 null page 和内核区） */
    const uint32_t ELF_USER_MIN = 0x00100000u;
    const uint32_t ELF_USER_MAX = 0xC0000000u;

    if (size < sizeof(elf32_ehdr_t)) return -1;
    eh = (const elf32_ehdr_t *)data;
    if (*(const uint32_t *)eh->e_ident != ELF_MAGIC) return -1;
    if (eh->e_ident[4] != ELFCLASS32 || eh->e_ident[5] != ELFDATA2LSB) return -1;
    if (eh->e_type != ET_EXEC) return -1;
    if (eh->e_machine != EM_386) return -1;
    if (eh->e_phentsize != sizeof(elf32_phdr_t)) return -1;

    /* 1. PHDR 表必须完整落在文件内 */
    ph_table_end = eh->e_phoff + (uint32_t)eh->e_phnum * eh->e_phentsize;
    if (eh->e_phoff > size || ph_table_end > size || ph_table_end < eh->e_phoff) {
        vga_printf("elf_load: PHDR table OOB (phoff=%u phnum=%u size=%u)\n",
                   eh->e_phoff, eh->e_phnum, size);
        return -1;
    }

    /* 2. 入口地址必须在合法用户空间 */
    if (eh->e_entry < ELF_USER_MIN || eh->e_entry >= ELF_USER_MAX) {
        vga_printf("elf_load: entry 0x%x out of user range\n", eh->e_entry);
        return -1;
    }

    ph = (const elf32_phdr_t *)(data + eh->e_phoff);

    for (i = 0; i < eh->e_phnum; i++) {
        uint32_t vstart, vend, page, copied;
        uint32_t seg_end;

        if (ph[i].p_type != PT_LOAD) continue;
        if (ph[i].p_memsz == 0) continue;

        /* 3. p_filesz <= p_memsz */
        if (ph[i].p_filesz > ph[i].p_memsz) {
            vga_printf("elf_load: PT_LOAD[%u] filesz(%u) > memsz(%u)\n",
                       i, ph[i].p_filesz, ph[i].p_memsz);
            return -1;
        }

        /* 4. 数据区必须完整落在文件内 */
        if (ph[i].p_offset > size ||
            ph[i].p_filesz > size - ph[i].p_offset) {
            vga_printf("elf_load: PT_LOAD[%u] file data OOB\n", i);
            return -1;
        }

        /* 5. vaddr 范围 + 溢出检查 */
        if (ph[i].p_vaddr < ELF_USER_MIN || ph[i].p_vaddr >= ELF_USER_MAX) {
            vga_printf("elf_load: PT_LOAD[%u] vaddr 0x%x out of user range\n",
                       i, ph[i].p_vaddr);
            return -1;
        }
        seg_end = ph[i].p_vaddr + ph[i].p_memsz;
        if (seg_end < ph[i].p_vaddr || seg_end > ELF_USER_MAX) {
            vga_printf("elf_load: PT_LOAD[%u] vaddr+memsz overflow\n", i);
            return -1;
        }

        vstart = ph[i].p_vaddr & 0xFFFFF000;
        vend   = (seg_end + 0xFFF) & 0xFFFFF000;
        vga_printf("elf_load: PT_LOAD[%u] vaddr=0x%x memsz=0x%x pages 0x%x..0x%x\n",
                   i, ph[i].p_vaddr, ph[i].p_memsz, vstart, vend);

        for (page = vstart; page < vend; page += PAGE_SIZE) {
            void *phys = pmm_alloc_page();
            if (!phys) { vga_printf("elf_load: OOM\n"); return -1; }
            vmm_map_page(page, (uint32_t)phys, PAGE_PRESENT | PAGE_RW | PAGE_USER);
            for (j = 0; j < PAGE_SIZE; j++) *(uint8_t *)(page + j) = 0;
        }

        for (copied = 0; copied < ph[i].p_filesz; copied++)
            *(uint8_t *)(ph[i].p_vaddr + copied) = data[ph[i].p_offset + copied];
    }

    *entry_out = eh->e_entry;
    vga_printf("elf_load: OK entry=0x%x\n", eh->e_entry);
    return 0;
}
