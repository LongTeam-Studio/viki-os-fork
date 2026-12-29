#include "../include/ext2.h"
#include "../include/ata.h"
#include "../include/vga.h"

static ext2_superblock_t superblock;
static uint16_t block_buffer[2048];
static uint16_t ind_buffer[2048];  /* 4KB buffer for indirect block */
static uint32_t g_block_bitmap = 2;
static uint32_t g_inode_bitmap = 3;
static uint32_t g_inode_table = 4;

static void mem_zero(void *dst, uint32_t n) {
    uint8_t *d = (uint8_t *)dst;
    while (n--) *d++ = 0;
}

/* ★ forward decls for later use */
static void ext2_update_free_counts(int delta_blocks, int delta_inodes);
static uint32_t get_block_size(void);
static void ext2_free_block(uint32_t blk);
static void ext2_free_inode(uint32_t ino);

/* ================= ext2_update_free_counts —— 更新 superblock + GDT 计数 =================
 * delta_blocks / delta_inodes 可正可负 —— 正=释放，负=分配
 */
static void ext2_update_free_counts(int delta_blocks, int delta_inodes) {
    uint32_t bs = get_block_size();
    uint8_t *gdt;

    if (delta_blocks || delta_inodes) {
        /* ---- superblock: read-modify-write，只改 2 个字段 ---- */
        ata_read_sectors(2, 2, block_buffer);
        {
            ext2_superblock_t *sb_disk = (ext2_superblock_t *)block_buffer;
            if (delta_blocks > 0) {
                sb_disk->s_free_blocks_count += (uint32_t)delta_blocks;
                superblock.s_free_blocks_count += (uint32_t)delta_blocks;
            } else if (delta_blocks < 0) {
                uint32_t d = (uint32_t)(-delta_blocks);
                if (sb_disk->s_free_blocks_count >= d) {
                    sb_disk->s_free_blocks_count -= d;
                    superblock.s_free_blocks_count -= d;
                }
            }
            if (delta_inodes > 0) {
                sb_disk->s_free_inodes_count += (uint32_t)delta_inodes;
                superblock.s_free_inodes_count += (uint32_t)delta_inodes;
            } else if (delta_inodes < 0) {
                uint32_t d = (uint32_t)(-delta_inodes);
                if (sb_disk->s_free_inodes_count >= d) {
                    sb_disk->s_free_inodes_count -= d;
                    superblock.s_free_inodes_count -= d;
                }
            }
        }
        ata_write_sectors(2, 2, block_buffer);

        /* ---- GDT group 0: bg_free_blocks_count @+12, bg_free_inodes_count @+14 ---- */
        {
            uint32_t gdt_sector = (superblock.s_first_data_block + 1) * (bs / 512);
            ata_read_sectors(gdt_sector, 1, block_buffer);
            gdt = (uint8_t *)block_buffer;
            uint16_t *fb = (uint16_t *)(gdt + 12);
            uint16_t *fi = (uint16_t *)(gdt + 14);
            if (delta_blocks > 0 && *fb + delta_blocks <= 65535) *fb += (uint16_t)delta_blocks;
            else if (delta_blocks < 0 && *fb >= (uint16_t)(-delta_blocks)) *fb -= (uint16_t)(-delta_blocks);
            if (delta_inodes > 0 && *fi + delta_inodes <= 65535) *fi += (uint16_t)delta_inodes;
            else if (delta_inodes < 0 && *fi >= (uint16_t)(-delta_inodes)) *fi -= (uint16_t)(-delta_inodes);
            ata_write_sectors(gdt_sector, 1, block_buffer);
        }
    }
}

static uint32_t get_block_size(void) {
    return 1024u << superblock.s_log_block_size;
}

static uint32_t get_inode_size(void) {
    return superblock.s_inode_size ? superblock.s_inode_size : 128u;
}

void ext2_read_inode(uint32_t inode_num, ext2_inode_t *inode_out) {
    uint32_t bs = get_block_size();
    uint32_t is = get_inode_size();
    uint32_t inode_index = inode_num - 1;
    uint32_t inode_offset = inode_index * is;
    uint32_t inode_block = g_inode_table + (inode_offset / bs);
    uint32_t offset_in_block = inode_offset % bs;
    uint32_t i;
    uint8_t *ptr;

    ata_read_sectors(inode_block * (bs / 512), bs / 512, block_buffer);
    ptr = (uint8_t *)block_buffer + offset_in_block;
    for (i = 0; i < sizeof(ext2_inode_t); i++) {
        ((uint8_t *)inode_out)[i] = ptr[i];
    }
}

static void ext2_write_inode(uint32_t inode_num, ext2_inode_t *inode) {
    uint32_t bs = get_block_size();
    uint32_t is = get_inode_size();
    uint32_t inode_index = inode_num - 1;
    uint32_t inode_offset = inode_index * is;
    uint32_t inode_block = g_inode_table + (inode_offset / bs);
    uint32_t offset_in_block = inode_offset % bs;
    uint32_t i;
    uint8_t *ptr;

    ata_read_sectors(inode_block * (bs / 512), bs / 512, block_buffer);
    ptr = (uint8_t *)block_buffer + offset_in_block;
    for (i = 0; i < sizeof(ext2_inode_t); i++) {
        ptr[i] = ((uint8_t *)inode)[i];
    }
    ata_write_sectors(inode_block * (bs / 512), bs / 512, block_buffer);
}

static uint32_t ext2_alloc_block(void) {
    uint32_t bs = get_block_size();
    uint32_t i;
    uint8_t *bm = (uint8_t *)block_buffer;

    ata_read_sectors(g_block_bitmap * (bs / 512), bs / 512, block_buffer);
    for (i = 13; i < superblock.s_blocks_count; i++) {
        uint32_t byte_i = i / 8;
        uint32_t bit_i = i % 8;
        if (!(bm[byte_i] & (1u << bit_i))) {
            bm[byte_i] |= (1u << bit_i);
            ata_write_sectors(g_block_bitmap * (bs / 512), bs / 512, block_buffer);
            ext2_update_free_counts(-1, 0);   /* ★ 计数 -1 */
            return i;
        }
    }
    return 0;
}

static uint32_t ext2_alloc_inode(void) {
    uint32_t bs = get_block_size();
    uint32_t i;
    uint8_t *bm = (uint8_t *)block_buffer;

    ata_read_sectors(g_inode_bitmap * (bs / 512), bs / 512, block_buffer);
    for (i = 11; i < superblock.s_inodes_count; i++) {
        /* ★ ext2 规范: bit (i-1) = inode i (原来用 bit i 是 off-by-one) */
        uint32_t idx    = i - 1;
        uint32_t byte_i = idx / 8;
        uint32_t bit_i  = idx % 8;
        if (!(bm[byte_i] & (1u << bit_i))) {
            bm[byte_i] |= (1u << bit_i);
            ata_write_sectors(g_inode_bitmap * (bs / 512), bs / 512, block_buffer);
            ext2_update_free_counts(0, -1);   /* ★ 计数 -1 */
            return i;
        }
    }
    return 0;
}
int ext2_format(uint32_t total_sectors) {
    uint32_t bs = 4096;
    uint32_t total_blocks = total_sectors / 8;
    ext2_superblock_t *sb = (ext2_superblock_t *)block_buffer;
    ext2_inode_t *root;
    ext2_dir_entry_t *entry;
    uint32_t i;

    vga_printf("Formatting drive to EXT2 (%u blocks)...\n", total_blocks);

    mem_zero(block_buffer, bs);
    sb->s_inodes_count = total_blocks;
    sb->s_blocks_count = total_blocks;
    sb->s_free_blocks_count = total_blocks - 13;
    sb->s_free_inodes_count = total_blocks - 10;
    sb->s_first_data_block = 0;
    sb->s_log_block_size = 2;
    sb->s_blocks_per_group = total_blocks;
    sb->s_inodes_per_group = total_blocks;
    sb->s_magic = 0xEF53;
    sb->s_state = 1;
    sb->s_rev_level = 1;
    sb->s_inode_size = 128;
    sb->s_first_ino = 11;
    ata_write_sectors(2, 2, block_buffer);

    mem_zero(block_buffer, bs);
    ((uint32_t *)block_buffer)[0] = 2;
    ((uint32_t *)block_buffer)[1] = 3;
    ((uint32_t *)block_buffer)[2] = 4;
    ata_write_sectors(1 * (bs / 512), bs / 512, block_buffer);

    mem_zero(block_buffer, bs);
    for (i = 0; i <= 12; i++) {
        block_buffer[i / 8] |= (1u << (i % 8));
    }
    ata_write_sectors(g_block_bitmap * (bs / 512), bs / 512, block_buffer);

    mem_zero(block_buffer, bs);
    ((uint8_t *)block_buffer)[0] = 0x03;
    ata_write_sectors(g_inode_bitmap * (bs / 512), bs / 512, block_buffer);

    mem_zero(block_buffer, bs);
    root = (ext2_inode_t *)((uint8_t *)block_buffer + 128);
    root->i_mode = 0x41ED;
    root->i_size = bs;
    root->i_links_count = 2;
    root->i_block[0] = 12;
    ata_write_sectors(4 * (bs / 512), bs / 512, block_buffer);

    mem_zero(block_buffer, bs);
    entry = (ext2_dir_entry_t *)block_buffer;
    entry->inode = 2;
    entry->rec_len = 12;
    entry->name_len = 1;
    entry->file_type = 2;
    entry->name[0] = '.';

    entry = (ext2_dir_entry_t *)((uint8_t *)block_buffer + 12);
    entry->inode = 2;
    entry->rec_len = bs - 12;
    entry->name_len = 2;
    entry->file_type = 2;
    entry->name[0] = '.';
    entry->name[1] = '.';
    ata_write_sectors(12 * (bs / 512), bs / 512, block_buffer);

    vga_printf("Format complete!\n");
    return 0;
}

int ext2_init(void) {
    ext2_superblock_t *sb;
    ata_read_sectors(2, 2, block_buffer);
    sb = (ext2_superblock_t *)block_buffer;
    if (sb->s_magic == 0xEF53) {
        superblock = *sb;
        {
            uint32_t bs2 = 1024u << sb->s_log_block_size;
            ata_read_sectors((sb->s_first_data_block + 1) * (bs2 / 512), 1, block_buffer);
            g_block_bitmap = ((uint32_t *)block_buffer)[0];
            g_inode_bitmap = ((uint32_t *)block_buffer)[1];
            g_inode_table  = ((uint32_t *)block_buffer)[2];
            vga_printf("EXT2: gdt(block_bm=%u inode_bm=%u inode_tbl=%u)\n", g_block_bitmap, g_inode_bitmap, g_inode_table);
        }
        vga_printf("EXT2: Filesystem detected!\n");
        return 0;
    }
    vga_printf("EXT2: Magic mismatch!\n");
    return -1;
}

void ext2_list_root(void) {
    uint32_t bs = get_block_size();
    ext2_inode_t root_inode;
    uint32_t dir_block, offset = 0;
    uint8_t *ptr;
    ext2_dir_entry_t *entry;
    char name[64];
    uint32_t name_len, i;

    ext2_read_inode(2, &root_inode);
    vga_printf("EXT2: Files in /:\n");
    dir_block = root_inode.i_block[0];
    if (dir_block == 0) return;

    ata_read_sectors(dir_block * (bs / 512), bs / 512, block_buffer);
    ptr = (uint8_t *)block_buffer;
    while (offset < root_inode.i_size) {
        entry = (ext2_dir_entry_t *)(ptr + offset);
        if (entry->inode == 0 || entry->rec_len == 0) break;
        name_len = entry->name_len > 63 ? 63 : entry->name_len;
        for (i = 0; i < name_len; i++) name[i] = entry->name[i];
        name[name_len] = 0;
        vga_printf("  - %s (inode %u)\n", name, entry->inode);
        offset += entry->rec_len;
    }
}
int ext2_create_file(const char *name, const char *content) {
    uint32_t bs = get_block_size();
    ext2_inode_t root_inode;
    ext2_inode_t new_inode;
    uint32_t dir_block;
    uint8_t *ptr;
    uint32_t offset = 0;
    ext2_dir_entry_t *entry;
    uint32_t last_offset = 0;
    ext2_dir_entry_t *last_entry;
    uint32_t name_len = 0, content_len = 0;
    uint32_t new_ino, new_blk;
    uint32_t actual_len, remain_len, last_min_len;
    uint32_t i;

    while (name[name_len]) name_len++;
    while (content[content_len]) content_len++;
    if (name_len == 0 || name_len > 254) return -1;
    if (content_len >= bs) return -1;

    ext2_read_inode(2, &root_inode);
    dir_block = root_inode.i_block[0];
    if (dir_block == 0) return -1;

    ata_read_sectors(dir_block * (bs / 512), bs / 512, block_buffer);
    ptr = (uint8_t *)block_buffer;
    while (offset < root_inode.i_size) {
        entry = (ext2_dir_entry_t *)(ptr + offset);
        if (entry->rec_len == 0) break;
        last_offset = offset;
        offset += entry->rec_len;
    }
    last_entry = (ext2_dir_entry_t *)(ptr + last_offset);

    actual_len = 8 + name_len;
    if (actual_len % 4) actual_len += 4 - (actual_len % 4);
    last_min_len = 8 + last_entry->name_len;
    if (last_min_len % 4) last_min_len += 4 - (last_min_len % 4);
    if (last_entry->rec_len < last_min_len + actual_len) {
        vga_printf("No space in last dir entry.\n");
        return -1;
    }
    remain_len = last_entry->rec_len - last_min_len;

    new_ino = ext2_alloc_inode();
    if (new_ino == 0) { vga_printf("No free inode.\n"); return -1; }
    new_blk = ext2_alloc_block();
    if (new_blk == 0) { vga_printf("No free block.\n"); return -1; }

    mem_zero(block_buffer, bs);
    for (i = 0; i <= content_len; i++) {
        ((uint8_t *)block_buffer)[i] = (uint8_t)content[i];
    }
    ata_write_sectors(new_blk * (bs / 512), bs / 512, block_buffer);

    mem_zero(&new_inode, sizeof(new_inode));
    new_inode.i_mode = 0x81A4;
    new_inode.i_size = content_len;
    new_inode.i_links_count = 1;
    new_inode.i_block[0] = new_blk;
    ext2_write_inode(new_ino, &new_inode);

    ata_read_sectors(dir_block * (bs / 512), bs / 512, block_buffer);
    ptr = (uint8_t *)block_buffer;
    last_entry = (ext2_dir_entry_t *)(ptr + last_offset);

    last_entry->rec_len = last_min_len;
    entry = (ext2_dir_entry_t *)(ptr + last_offset + last_min_len);
    entry->inode = new_ino;
    entry->rec_len = remain_len;
    entry->name_len = name_len;
    entry->file_type = 1;
    for (i = 0; i < name_len; i++) entry->name[i] = name[i];
    entry->name[name_len] = 0;

    ata_write_sectors(dir_block * (bs / 512), bs / 512, block_buffer);
    vga_printf("EXT2: created '%s' (inode %u, block %u)\n", name, new_ino, new_blk);
    return 0;
}
int ext2_create_dir(const char *name) {
    uint32_t bs = get_block_size();
    ext2_inode_t root_inode;
    ext2_inode_t new_inode;
    uint32_t dir_block;
    uint8_t *ptr;
    uint32_t offset = 0;
    ext2_dir_entry_t *entry;
    uint32_t last_offset = 0;
    ext2_dir_entry_t *last_entry;
    uint32_t name_len = 0;
    uint32_t new_ino, new_blk;
    uint32_t actual_len, remain_len, last_min_len;
    uint32_t i;

    while (name[name_len]) name_len++;
    if (name_len == 0 || name_len > 254) return -1;

    ext2_read_inode(2, &root_inode);
    dir_block = root_inode.i_block[0];
    if (dir_block == 0) return -1;

    ata_read_sectors(dir_block * (bs / 512), bs / 512, block_buffer);
    ptr = (uint8_t *)block_buffer;
    while (offset < root_inode.i_size) {
        entry = (ext2_dir_entry_t *)(ptr + offset);
        if (entry->rec_len == 0) break;
        last_offset = offset;
        offset += entry->rec_len;
    }
    last_entry = (ext2_dir_entry_t *)(ptr + last_offset);

    actual_len = 8 + name_len;
    if (actual_len % 4) actual_len += 4 - (actual_len % 4);
    last_min_len = 8 + last_entry->name_len;
    if (last_min_len % 4) last_min_len += 4 - (last_min_len % 4);
    if (last_entry->rec_len < last_min_len + actual_len) {
        vga_printf("No space in last dir entry.\n");
        return -1;
    }
    remain_len = last_entry->rec_len - last_min_len;

    new_ino = ext2_alloc_inode();
    if (new_ino == 0) { vga_printf("No free inode.\n"); return -1; }
    new_blk = ext2_alloc_block();
    if (new_blk == 0) { vga_printf("No free block.\n"); return -1; }

    mem_zero(block_buffer, bs);
    entry = (ext2_dir_entry_t *)block_buffer;
    entry->inode = new_ino;
    entry->rec_len = 12;
    entry->name_len = 1;
    entry->file_type = 2;
    entry->name[0] = '.';

    entry = (ext2_dir_entry_t *)((uint8_t *)block_buffer + 12);
    entry->inode = 2;
    entry->rec_len = bs - 12;
    entry->name_len = 2;
    entry->file_type = 2;
    entry->name[0] = '.';
    entry->name[1] = '.';
    ata_write_sectors(new_blk * (bs / 512), bs / 512, block_buffer);

    mem_zero(&new_inode, sizeof(new_inode));
    new_inode.i_mode = 0x41ED;
    new_inode.i_size = bs;
    new_inode.i_links_count = 2;
    new_inode.i_block[0] = new_blk;
    ext2_write_inode(new_ino, &new_inode);

    ata_read_sectors(dir_block * (bs / 512), bs / 512, block_buffer);
    ptr = (uint8_t *)block_buffer;
    last_entry = (ext2_dir_entry_t *)(ptr + last_offset);

    last_entry->rec_len = last_min_len;
    entry = (ext2_dir_entry_t *)(ptr + last_offset + last_min_len);
    entry->inode = new_ino;
    entry->rec_len = remain_len;
    entry->name_len = name_len;
    entry->file_type = 2;
    for (i = 0; i < name_len; i++) entry->name[i] = name[i];
    entry->name[name_len] = 0;

    ata_write_sectors(dir_block * (bs / 512), bs / 512, block_buffer);
    vga_printf("EXT2: created dir '%s' (inode %u, block %u)\n", name, new_ino, new_blk);
    return 0;
}
uint32_t ext2_get_inode_by_name(const char *name) {
    uint32_t bs = get_block_size();
    ext2_inode_t root_inode;
    uint32_t dir_block, offset = 0;
    uint8_t *ptr;
    ext2_dir_entry_t *entry;
    uint32_t name_len = 0;
    uint32_t i;

    while (name[name_len]) name_len++;

    ext2_read_inode(2, &root_inode);
    dir_block = root_inode.i_block[0];
    if (dir_block == 0) return 0;

    ata_read_sectors(dir_block * (bs / 512), bs / 512, block_buffer);
    ptr = (uint8_t *)block_buffer;
    while (offset < root_inode.i_size) {
        entry = (ext2_dir_entry_t *)(ptr + offset);
        if (entry->inode == 0 || entry->rec_len == 0) break;
        if (entry->name_len == name_len) {
            uint32_t match = 1;
            for (i = 0; i < name_len; i++) {
                if (entry->name[i] != name[i]) { match = 0; break; }
            }
            if (match) return entry->inode;
        }
        offset += entry->rec_len;
    }
    return 0;
}

void ext2_cat(uint32_t inode_num) {
    uint32_t bs = get_block_size();
    ext2_inode_t inode;
    uint32_t data_block;
    uint8_t *ptr;
    uint32_t i;

    if (inode_num == 0) {
        vga_printf("(file not found)\n");
        return;
    }

    ext2_read_inode(inode_num, &inode);
    if ((inode.i_mode & 0xF000) == 0x4000) {
        vga_printf("(directory, not a file)\n");
        return;
    }
    if (inode.i_size == 0) {
        vga_printf("(empty file)\n");
        return;
    }

    data_block = inode.i_block[0];
    if (data_block == 0) return;

    ata_read_sectors(data_block * (bs / 512), bs / 512, block_buffer);
    ptr = (uint8_t *)block_buffer;
    for (i = 0; i < inode.i_size; i++) {
        vga_putc(ptr[i]);
    }
    vga_printf("\n");
}
/* 读文件到缓冲区，返回实际读出的字节数，-1 表示错误
 * 只支持前 12 个直接块（最多 12*block_size = 48KB），暂时够用 */
int ext2_read_file(uint32_t inode_num, uint8_t *out_buf, uint32_t max_size) {
    uint32_t bs = get_block_size();
    ext2_inode_t inode;
    uint32_t to_read, offset, chunk, i, j;

    if (inode_num == 0 || out_buf == 0) return -1;

    ext2_read_inode(inode_num, &inode);

    if ((inode.i_mode & 0xF000) == 0x4000) return -1;  /* 目录 */
    if (inode.i_size == 0) return 0;

    to_read = inode.i_size;
    if (to_read > max_size) to_read = max_size;

    for (i = 0; i < 12; i++) {
        uint32_t blk = inode.i_block[i];
        if (blk == 0) break;
        offset = i * bs;
        if (offset >= to_read) break;
        chunk = to_read - offset;
        if (chunk > bs) chunk = bs;

        ata_read_sectors(blk * (bs / 512), bs / 512, block_buffer);
        for (j = 0; j < chunk; j++) {
            out_buf[offset + j] = ((uint8_t *)block_buffer)[j];
        }
    }

    /* 间接块：i_block[12]，覆盖 48KB 之后的文件内容 */
    if (to_read > 12u * bs && inode.i_block[12] != 0) {
        uint32_t ind_blk = inode.i_block[12];
        uint32_t ppb = bs / 4;
        uint32_t ind_idx;
        uint32_t ind_base = 12u * bs;

        ata_read_sectors(ind_blk * (bs / 512), bs / 512, ind_buffer);

        for (ind_idx = 0; ind_idx < ppb; ind_idx++) {
            uint32_t blk = ((uint32_t *)ind_buffer)[ind_idx];
            if (blk == 0) break;
            offset = ind_base + ind_idx * bs;
            if (offset >= to_read) break;
            chunk = to_read - offset;
            if (chunk > bs) chunk = bs;

            ata_read_sectors(blk * (bs / 512), bs / 512, block_buffer);
            for (j = 0; j < chunk; j++) {
                out_buf[offset + j] = ((uint8_t *)block_buffer)[j];
            }
        }
    }
    return (int)to_read;
}


/* ============ VFS L1 support ============ */

uint32_t ext2_dir_lookup(uint32_t dir_ino, const char *name, uint32_t name_len) {
    uint32_t bs = get_block_size();
    ext2_inode_t dir_inode;
    uint32_t bi, total_blocks, offset, limit;
    uint8_t *ptr;
    ext2_dir_entry_t *entry;

    if (dir_ino == 0) return 0;
    ext2_read_inode(dir_ino, &dir_inode);
    if ((dir_inode.i_mode & 0xF000) != 0x4000) return 0;

    total_blocks = (dir_inode.i_size + bs - 1) / bs;
    if (total_blocks > 12) total_blocks = 12;   /* direct blocks only */

    for (bi = 0; bi < total_blocks; bi++) {
        uint32_t blk = dir_inode.i_block[bi];
        if (blk == 0) break;
        ata_read_sectors(blk * (bs / 512), bs / 512, block_buffer);
        ptr = (uint8_t *)block_buffer;
        limit = bs;
        if (bi == total_blocks - 1 && dir_inode.i_size % bs)
            limit = dir_inode.i_size % bs;
        offset = 0;
        while (offset < limit) {
            entry = (ext2_dir_entry_t *)(ptr + offset);
            if (entry->rec_len == 0) break;
            if (entry->inode != 0 && entry->name_len == name_len) {
                uint32_t match = 1;
                for (uint32_t k = 0; k < name_len; k++) {
                    if (entry->name[k] != name[k]) { match = 0; break; }
                }
                if (match) return entry->inode;
            }
            offset += entry->rec_len;
        }
    }
    return 0;
}

uint32_t ext2_lookup_path(const char *path) {
    uint32_t cur_ino = 2;
    const char *p;
    char _relbuf[256];

    if (!path) return 0;

    /* ★ 相对路径 → 绝对路径（cwd 恒为 "/"）
     *   在 ext2 层做：这样 statx/fstatat64 等绕 vfs_lookup_path 的 path 也能认 */
    if (path[0] != '/') {
        const char *_q = path;
        while (_q[0] == '.' && _q[1] == '/') _q += 2;
        if ((_q[0] == '.' && _q[1] == 0) || _q[0] == 0) {
            path = "/";
        } else {
            int _i = 0;
            _relbuf[_i++] = '/';
            while (*_q && _i < 255) _relbuf[_i++] = *_q++;
            _relbuf[_i] = 0;
            path = _relbuf;
        }
    }
    if (path[0] != '/') return 0;

    p = path + 1;
    while (*p) {
        const char *seg = p;
        while (*p && *p != '/') p++;
        uint32_t seg_len = (uint32_t)(p - seg);
        if (seg_len == 0) { if (*p) p++; continue; }
        cur_ino = ext2_dir_lookup(cur_ino, seg, seg_len);
        if (cur_ino == 0) return 0;
        if (*p == '/') p++;
    }
    return cur_ino;
}

int ext2_read_range(uint32_t ino, uint32_t offset, uint8_t *buf, uint32_t len) {
    uint32_t bs = get_block_size();
    ext2_inode_t inode;
    uint32_t done = 0;

    if (ino == 0 || buf == 0) return -1;
    ext2_read_inode(ino, &inode);
    if (offset >= inode.i_size) return 0;
    if (offset + len > inode.i_size) len = inode.i_size - offset;

    while (done < len) {
        uint32_t cur = offset + done;
        uint32_t lb = cur / bs;
        uint32_t boff = cur % bs;
        uint32_t chunk = bs - boff;
        if (chunk > len - done) chunk = len - done;

        uint32_t phys = 0;
        if (lb < 12) {
            phys = inode.i_block[lb];
        } else if (lb < 12 + bs / 4) {
            if (inode.i_block[12] != 0) {
                ata_read_sectors(inode.i_block[12] * (bs / 512), bs / 512, ind_buffer);
                phys = ((uint32_t *)ind_buffer)[lb - 12];
            }
        }
        if (phys == 0) return -1;

        ata_read_sectors(phys * (bs / 512), bs / 512, block_buffer);
        for (uint32_t j = 0; j < chunk; j++)
            buf[done + j] = ((uint8_t *)block_buffer)[boff + j];
        done += chunk;
    }
    return (int)len;
}


int ext2_dir_next(uint32_t dir_ino, uint32_t *offset_io,
                  char *name_out, uint32_t *ino_out, uint8_t *type_out) {
    uint32_t bs = get_block_size();
    ext2_inode_t dir_inode;
    uint32_t off = *offset_io;
    uint32_t lb, boff, blk;
    ext2_dir_entry_t *e;

    if (dir_ino == 0) return -1;
    ext2_read_inode(dir_ino, &dir_inode);
    if ((dir_inode.i_mode & 0xF000) != 0x4000) return -1;
    if (off >= dir_inode.i_size) return -1;

    lb = off / bs;
    boff = off % bs;
    if (lb >= 12) return -1;
    blk = dir_inode.i_block[lb];
    if (blk == 0) return -1;

    ata_read_sectors(blk * (bs / 512), bs / 512, block_buffer);
    e = (ext2_dir_entry_t *)((uint8_t *)block_buffer + boff);
    if (e->rec_len == 0) return -1;

    if (e->inode == 0) {
        *offset_io += e->rec_len;
        return 0;
    }

    uint32_t nlen = e->name_len;
    if (nlen > 255) return -1;
    for (uint32_t i = 0; i < nlen; i++) name_out[i] = e->name[i];
    name_out[nlen] = 0;
    *ino_out = e->inode;
    *type_out = e->file_type;
    *offset_io += e->rec_len;
    return 1;
}


/* ================= ext2_write_file —— write data at offset ================= */
int ext2_write_file(uint32_t ino, uint32_t offset, const void *buf, uint32_t len) {
    if (ino == 0 || !buf) return -1;
    ext2_inode_t inode;
    ext2_read_inode(ino, &inode);
    if ((inode.i_mode & 0xF000) != 0x8000) return -1;

    uint32_t bs = get_block_size();
    uint32_t written = 0;
    while (written < len) {
        uint32_t foff = offset + written;
        uint32_t bidx = foff / bs;
        uint32_t boff = foff % bs;
        if (bidx >= 12) break;   /* MVP: 只 direct blocks 0-11 (<=12KB) */

        uint32_t blk = inode.i_block[bidx];
        if (blk == 0) {
            blk = ext2_alloc_block();
            if (!blk) { if (written) break; return -1; }
            inode.i_block[bidx] = blk;
            mem_zero(block_buffer, bs);
        } else if (boff != 0 || (len - written) < bs) {
            ata_read_sectors(blk * (bs / 512), bs / 512, block_buffer);
        }

        uint32_t chunk = bs - boff;
        if (chunk > len - written) chunk = len - written;
        for (uint32_t i = 0; i < chunk; i++)
            ((uint8_t *)block_buffer)[boff + i] = ((const uint8_t *)buf)[written + i];
        ata_write_sectors(blk * (bs / 512), bs / 512, block_buffer);
        written += chunk;
    }

    if (offset + written > inode.i_size) inode.i_size = offset + written;
    {
        uint32_t nb = 0;
        for (int i = 0; i < 12; i++) if (inode.i_block[i]) nb++;
        inode.i_blocks = nb * (bs / 512);
    }
    ext2_write_inode(ino, &inode);
    return (int)written;
}

/* ================= ext2_create_file_at —— 父目录可配 ================= */
int ext2_create_file_at(uint32_t parent_ino, const char *name, uint32_t mode) {
    uint32_t bs = get_block_size();
    ext2_inode_t parent;
    ext2_inode_t new_inode;
    uint32_t dir_block;
    uint32_t offset = 0;
    uint32_t last_offset = 0;
    ext2_dir_entry_t *entry, *last_entry;
    uint32_t name_len = 0, new_ino;
    uint32_t actual_len, remain_len, last_min_len;
    uint32_t i;
    uint8_t *ptr;

    while (name[name_len]) name_len++;
    if (name_len == 0 || name_len > 254) return -1;

    ext2_read_inode(parent_ino, &parent);
    if ((parent.i_mode & 0xF000) != 0x4000) return -1;
    dir_block = parent.i_block[0];
    if (dir_block == 0) return -1;

    ata_read_sectors(dir_block * (bs / 512), bs / 512, block_buffer);
    ptr = (uint8_t *)block_buffer;

    /* 已存在检查 */
    while (offset < parent.i_size) {
        entry = (ext2_dir_entry_t *)(ptr + offset);
        if (entry->rec_len == 0) break;
        if (entry->inode != 0 && entry->name_len == name_len) {
            uint32_t match = 1;
            for (i = 0; i < name_len; i++)
                if (entry->name[i] != name[i]) { match = 0; break; }
            if (match) return -17;
        }
        last_offset = offset;
        offset += entry->rec_len;
    }
    last_entry = (ext2_dir_entry_t *)(ptr + last_offset);

    actual_len = 8 + name_len;
    if (actual_len % 4) actual_len += 4 - (actual_len % 4);
    last_min_len = 8 + last_entry->name_len;
    if (last_min_len % 4) last_min_len += 4 - (last_min_len % 4);
    if (last_entry->rec_len < last_min_len + actual_len) {
        vga_printf("EXT2: no space for '%s' in dir (need %u, have %u)\n",
                   name, last_min_len + actual_len, last_entry->rec_len);
        return -1;
    }
    remain_len = last_entry->rec_len - last_min_len;

    new_ino = ext2_alloc_inode();
    if (new_ino == 0) return -1;

    mem_zero(&new_inode, sizeof(new_inode));
    new_inode.i_mode = 0x8000 | (mode & 0xFFF);
    new_inode.i_size = 0;
    new_inode.i_links_count = 1;
    new_inode.i_blocks = 0;
    ext2_write_inode(new_ino, &new_inode);

    /* 插 dirent */
    ata_read_sectors(dir_block * (bs / 512), bs / 512, block_buffer);
    ptr = (uint8_t *)block_buffer;
    last_entry = (ext2_dir_entry_t *)(ptr + last_offset);
    last_entry->rec_len = last_min_len;
    entry = (ext2_dir_entry_t *)(ptr + last_offset + last_min_len);
    entry->inode = new_ino;
    entry->rec_len = remain_len;
    entry->name_len = name_len;
    entry->file_type = 1;
    for (i = 0; i < name_len; i++) entry->name[i] = name[i];
    entry->name[name_len] = 0;

    ata_write_sectors(dir_block * (bs / 512), bs / 512, block_buffer);
    vga_printf("EXT2: created '%s' (ino %u)\n", name, new_ino);
    return (int)new_ino;
}


/* ================= ext2_truncate —— 清空文件（不 free 块） ================= */
void ext2_truncate(uint32_t ino) {
    if (ino == 0) return;
    ext2_inode_t inode;
    ext2_read_inode(ino, &inode);
    if ((inode.i_mode & 0xF000) != 0x8000) return;

    /* ★ free 直接 block（i_block[0..11]）+ 清 i_block[] */
    for (int i = 0; i < 12; i++) {
        if (inode.i_block[i]) {
            ext2_free_block(inode.i_block[i]);   /* 内部会 update_free_counts(+1, 0) */
            inode.i_block[i] = 0;
        }
    }
    /* 间接块（i_block[12/13/14]）—— 我们的文件小，暂未用过；
       若将来有，要额外 free 间接块本身 + 其指向的数据块 */
    inode.i_block[12] = 0;
    inode.i_block[13] = 0;
    inode.i_block[14] = 0;
    inode.i_size = 0;
    inode.i_blocks = 0;
    ext2_write_inode(ino, &inode);
}


/* ================= ext2_lookup_in_dir —— 在指定目录下找 name ================= */
uint32_t ext2_lookup_in_dir(uint32_t parent_ino, const char *name) {
    uint32_t bs = get_block_size();
    ext2_inode_t parent;
    uint32_t dir_block, offset = 0;
    uint8_t *ptr;
    ext2_dir_entry_t *entry;
    uint32_t name_len = 0;
    uint32_t i;

    while (name[name_len]) name_len++;

    ext2_read_inode(parent_ino, &parent);
    if ((parent.i_mode & 0xF000) != 0x4000) return 0;
    dir_block = parent.i_block[0];
    if (dir_block == 0) return 0;

    ata_read_sectors(dir_block * (bs / 512), bs / 512, block_buffer);
    ptr = (uint8_t *)block_buffer;
    while (offset < parent.i_size) {
        entry = (ext2_dir_entry_t *)(ptr + offset);
        if (entry->rec_len == 0) break;
        if (entry->inode != 0 && entry->name_len == name_len) {
            uint32_t match = 1;
            for (i = 0; i < name_len; i++) {
                if (entry->name[i] != name[i]) { match = 0; break; }
            }
            if (match) return entry->inode;
        }
        offset += entry->rec_len;
    }
    return 0;
}

/* ================= ext2_remove_dir_entry —— 删 dirent + rec_len 合并 ================= */
static int ext2_remove_dir_entry(uint32_t parent_ino, const char *name) {
    uint32_t bs = get_block_size();
    ext2_inode_t parent;
    uint32_t dir_block;
    uint32_t offset = 0, prev_offset = 0;
    uint8_t *ptr;
    ext2_dir_entry_t *entry, *prev_entry;
    uint32_t name_len = 0;
    uint32_t i;
    int found = 0;

    while (name[name_len]) name_len++;

    ext2_read_inode(parent_ino, &parent);
    if ((parent.i_mode & 0xF000) != 0x4000) return -1;
    dir_block = parent.i_block[0];
    if (dir_block == 0) return -1;

    ata_read_sectors(dir_block * (bs / 512), bs / 512, block_buffer);
    ptr = (uint8_t *)block_buffer;

    while (offset < parent.i_size) {
        entry = (ext2_dir_entry_t *)(ptr + offset);
        if (entry->rec_len == 0) break;
        if (entry->inode != 0 && entry->name_len == name_len) {
            uint32_t match = 1;
            for (i = 0; i < name_len; i++) {
                if (entry->name[i] != name[i]) { match = 0; break; }
            }
            if (match) {
                found = 1;
                if (offset == 0) {
                    /* 首个 dirent —— 无 prev 无法合并 —— 清 inode 位让 ls 跳过 */
                    entry->inode = 0;
                } else {
                    /* 合并到 prev —— rec_len 相加 */
                    prev_entry = (ext2_dir_entry_t *)(ptr + prev_offset);
                    prev_entry->rec_len = (uint16_t)(prev_entry->rec_len + entry->rec_len);
                }
                break;
            }
        }
        prev_offset = offset;
        offset += entry->rec_len;
    }

    if (!found) return -2;
    ata_write_sectors(dir_block * (bs / 512), bs / 512, block_buffer);
    return 0;
}

/* ================= ext2_free_block —— block bitmap 清 0 (block 0-based) ================= */
static void ext2_free_block(uint32_t blk) {
    uint32_t bs = get_block_size();
    uint8_t *bm;
    if (blk == 0 || blk >= superblock.s_blocks_count) return;
    ata_read_sectors(g_block_bitmap * (bs / 512), bs / 512, block_buffer);
    bm = (uint8_t *)block_buffer;
    bm[blk / 8] &= (uint8_t)~(1u << (blk % 8));
    ata_write_sectors(g_block_bitmap * (bs / 512), bs / 512, block_buffer);
    ext2_update_free_counts(+1, 0);   /* ★ 计数 +1 */
}

/* ================= ext2_free_inode —— inode bitmap 清 0 (bit i-1 = inode i) ================= */
static void ext2_free_inode(uint32_t ino) {
    uint32_t bs = get_block_size();
    uint8_t *bm;
    uint32_t idx;
    if (ino == 0) return;
    idx = ino - 1;   /* ★ off-by-one 与 alloc_inode 一致 */
    ata_read_sectors(g_inode_bitmap * (bs / 512), bs / 512, block_buffer);
    bm = (uint8_t *)block_buffer;
    bm[idx / 8] &= (uint8_t)~(1u << (idx % 8));
    ata_write_sectors(g_inode_bitmap * (bs / 512), bs / 512, block_buffer);
    ext2_update_free_counts(0, +1);   /* ★ 计数 +1 */
}

/* ================= ext2_unlink —— dirent 删 → links-- → free ================= */
int ext2_unlink(uint32_t parent_ino, const char *name) {
    uint32_t ino;
    ext2_inode_t inode;
    int r;

    ino = ext2_lookup_in_dir(parent_ino, name);
    if (ino == 0) return -2;   /* -ENOENT */

    ext2_read_inode(ino, &inode);
    if ((inode.i_mode & 0xF000) == 0x4000) return -21;   /* -EISDIR */

    /* 1. 先删 dirent —— 顺序很重要（先父目录干净，再 free inode） */
    r = ext2_remove_dir_entry(parent_ino, name);
    if (r < 0) return r;

    /* 2. links_count-- */
    if (inode.i_links_count > 0) inode.i_links_count--;

    /* 3. links==0 → free blocks + free inode */
    if (inode.i_links_count == 0) {
        for (int i = 0; i < 12; i++) {
            if (inode.i_block[i]) {
                ext2_free_block(inode.i_block[i]);
                inode.i_block[i] = 0;
            }
        }
        inode.i_block[12] = 0;
        inode.i_block[13] = 0;
        inode.i_block[14] = 0;
        inode.i_size = 0;
        inode.i_blocks = 0;
        ext2_free_inode(ino);
    }

    ext2_write_inode(ino, &inode);
    return 0;
}


/* ================= ext2_create_dir_at —— parent-parameterized mkdir ================= */
int ext2_create_dir_at(uint32_t parent_ino, const char *name, uint32_t mode) {
    uint32_t bs = get_block_size();
    ext2_inode_t parent_inode;
    ext2_inode_t new_inode;
    uint32_t dir_block;
    uint8_t *ptr;
    uint32_t offset = 0;
    ext2_dir_entry_t *entry;
    uint32_t last_offset = 0;
    ext2_dir_entry_t *last_entry;
    uint32_t name_len = 0;
    uint32_t new_ino, new_blk;
    uint32_t actual_len, remain_len, last_min_len;
    uint32_t i;

    while (name[name_len]) name_len++;
    if (name_len == 0 || name_len > 254) return -1;

    ext2_read_inode(parent_ino, &parent_inode);
    if ((parent_inode.i_mode & 0xF000) != 0x4000) return -20;   /* -ENOTDIR */
    dir_block = parent_inode.i_block[0];
    if (dir_block == 0) return -1;

    ata_read_sectors(dir_block * (bs / 512), bs / 512, block_buffer);
    ptr = (uint8_t *)block_buffer;
    while (offset < parent_inode.i_size) {
        entry = (ext2_dir_entry_t *)(ptr + offset);
        if (entry->rec_len == 0) break;
        /* ★ 已存在检查（ext2_create_dir 漏了这个）*/
        if (entry->inode != 0 && entry->name_len == name_len) {
            uint32_t match = 1;
            for (i = 0; i < name_len; i++)
                if (entry->name[i] != name[i]) { match = 0; break; }
            if (match) return -17;   /* -EEXIST */
        }
        last_offset = offset;
        offset += entry->rec_len;
    }
    last_entry = (ext2_dir_entry_t *)(ptr + last_offset);

    actual_len = 8 + name_len;
    if (actual_len % 4) actual_len += 4 - (actual_len % 4);
    last_min_len = 8 + last_entry->name_len;
    if (last_min_len % 4) last_min_len += 4 - (last_min_len % 4);
    if (last_entry->rec_len < last_min_len + actual_len) {
        vga_printf("EXT2: no space for dir '%s' (need %u, have %u)\n",
                   name, last_min_len + actual_len, last_entry->rec_len);
        return -1;
    }
    remain_len = last_entry->rec_len - last_min_len;

    new_ino = ext2_alloc_inode();
    if (new_ino == 0) { vga_printf("No free inode.\n"); return -1; }
    new_blk = ext2_alloc_block();
    if (new_blk == 0) { vga_printf("No free block.\n"); return -1; }

    /* 新目录块的 dirent: . 和 .. */
    mem_zero(block_buffer, bs);
    entry = (ext2_dir_entry_t *)block_buffer;
    entry->inode = new_ino;
    entry->rec_len = 12;
    entry->name_len = 1;
    entry->file_type = 2;
    entry->name[0] = '.';

    entry = (ext2_dir_entry_t *)((uint8_t *)block_buffer + 12);
    entry->inode = parent_ino;   /* ★ .. 指向 parent_ino（不是硬编码 2） */
    entry->rec_len = bs - 12;
    entry->name_len = 2;
    entry->file_type = 2;
    entry->name[0] = '.';
    entry->name[1] = '.';
    ata_write_sectors(new_blk * (bs / 512), bs / 512, block_buffer);

    mem_zero(&new_inode, sizeof(new_inode));
    if (mode & 0777)
        new_inode.i_mode = 0x4000 | (mode & 0777);
    else
        new_inode.i_mode = 0x41ED;   /* 默认 0755 */
    new_inode.i_size = bs;
    new_inode.i_links_count = 2;   /* . 和 ..
                                      新目录刚建,links=2 */
    new_inode.i_block[0] = new_blk;
    ext2_write_inode(new_ino, &new_inode);

    /* ★ 父 links_count++（新目录的 .. 引用父 —— 原 create_dir 漏了）*/
    parent_inode.i_links_count++;
    ext2_write_inode(parent_ino, &parent_inode);

    /* 父 dirent 插 name → new_ino */
    ata_read_sectors(dir_block * (bs / 512), bs / 512, block_buffer);
    ptr = (uint8_t *)block_buffer;
    last_entry = (ext2_dir_entry_t *)(ptr + last_offset);
    last_entry->rec_len = last_min_len;
    entry = (ext2_dir_entry_t *)(ptr + last_offset + last_min_len);
    entry->inode = new_ino;
    entry->rec_len = remain_len;
    entry->name_len = name_len;
    entry->file_type = 2;
    for (i = 0; i < name_len; i++) entry->name[i] = name[i];
    entry->name[name_len] = 0;
    ata_write_sectors(dir_block * (bs / 512), bs / 512, block_buffer);

    vga_printf("EXT2: created dir '%s' (inode %u, block %u, parent %u)\n",
               name, new_ino, new_blk, parent_ino);
    return 0;
}


/* ================= ext2_rmdir —— 删空目录 ================= */
int ext2_rmdir(uint32_t parent_ino, const char *name) {
    uint32_t bs = get_block_size();
    uint32_t ino, dir_block;
    ext2_inode_t dir_inode, parent_inode;
    uint8_t *ptr;
    uint32_t offset = 0;
    ext2_dir_entry_t *entry;
    uint32_t name_len = 0;
    uint32_t i;
    int is_empty = 1;

    while (name[name_len]) name_len++;
    if (name_len == 0 || name_len > 254) return -1;

    ino = ext2_lookup_in_dir(parent_ino, name);
    if (ino == 0) return -2;

    ext2_read_inode(ino, &dir_inode);
    if ((dir_inode.i_mode & 0xF000) != 0x4000) return -20;

    /* 空目录检查:只允许 . 和 .. */
    dir_block = dir_inode.i_block[0];
    if (dir_block == 0) return -1;
    ata_read_sectors(dir_block * (bs / 512), bs / 512, block_buffer);
    ptr = (uint8_t *)block_buffer;
    while (offset < dir_inode.i_size) {
        entry = (ext2_dir_entry_t *)(ptr + offset);
        if (entry->rec_len == 0) break;
        if (entry->inode != 0) {
            int is_dot    = (entry->name_len == 1 && entry->name[0] == '.');
            int is_dotdot = (entry->name_len == 2 && entry->name[0] == '.' && entry->name[1] == '.');
            if (!is_dot && !is_dotdot) { is_empty = 0; break; }
        }
        offset += entry->rec_len;
    }
    if (!is_empty) return -39;   /* -ENOTEMPTY */

    int r = ext2_remove_dir_entry(parent_ino, name);
    if (r < 0) return r;

    for (i = 0; i < 12; i++) {
        if (dir_inode.i_block[i]) {
            ext2_free_block(dir_inode.i_block[i]);
            dir_inode.i_block[i] = 0;
        }
    }
    dir_inode.i_size = 0;
    dir_inode.i_blocks = 0;
    dir_inode.i_links_count = 0;
    ext2_write_inode(ino, &dir_inode);
    ext2_free_inode(ino);

    /* parent links_count-- */
    ext2_read_inode(parent_ino, &parent_inode);
    if (parent_inode.i_links_count > 0) parent_inode.i_links_count--;
    ext2_write_inode(parent_ino, &parent_inode);

    vga_printf("EXT2: rmdir '%s' (inode %u)\n", name, ino);
    return 0;
}
