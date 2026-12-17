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

static uint32_t get_block_size(void) {
    return 1024u << superblock.s_log_block_size;
}

static uint32_t get_inode_size(void) {
    return superblock.s_inode_size ? superblock.s_inode_size : 128u;
}

static void ext2_read_inode(uint32_t inode_num, ext2_inode_t *inode_out) {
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
        uint32_t byte_i = i / 8;
        uint32_t bit_i = i % 8;
        if (!(bm[byte_i] & (1u << bit_i))) {
            bm[byte_i] |= (1u << bit_i);
            ata_write_sectors(g_inode_bitmap * (bs / 512), bs / 512, block_buffer);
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
