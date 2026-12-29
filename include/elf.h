#ifndef ELF_H
#define ELF_H

#include <stdint.h>

#define ELF_MAGIC      0x464C457Fu
#define ELFCLASS32     1
#define ELFDATA2LSB    1
#define EM_386         3
#define ET_EXEC        2
#define ET_DYN        3
#define PT_NULL        0
#define PT_LOAD        1
#define PF_X           1
#define PF_W           2
#define PF_R           4

typedef struct {
    uint8_t  e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint32_t e_entry;
    uint32_t e_phoff;
    uint32_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} __attribute__((packed)) elf32_ehdr_t;

typedef struct {
    uint32_t p_type;
    uint32_t p_offset;
    uint32_t p_vaddr;
    uint32_t p_paddr;
    uint32_t p_filesz;
    uint32_t p_memsz;
    uint32_t p_flags;
    uint32_t p_align;
} __attribute__((packed)) elf32_phdr_t;

void elf_dump(const uint8_t *data, uint32_t size);
int  elf_load(const uint8_t *data, uint32_t size, uint32_t *entry_out);

#endif


/* ===== ELF dynamic + relocation (Phase 1 ET_DYN/PIE) ===== */
#ifndef PT_DYNAMIC
#define PT_DYNAMIC   2
#endif
#ifndef PT_INTERP
#define PT_INTERP    3
#endif

#define DT_NULL      0
#define DT_NEEDED    1
#define DT_REL       17
#define DT_RELSZ     18
#define DT_RELENT    19

#define R_386_NONE      0
#define R_386_RELATIVE  8

typedef struct {
    uint32_t d_tag;
    uint32_t d_val;
} __attribute__((packed)) elf32_dyn_t;

typedef struct {
    uint32_t r_offset;
    uint32_t r_info;
} __attribute__((packed)) elf32_rel_t;
