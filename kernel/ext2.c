#include "../include/ext2.h"
#include "../include/ata.h"
#include "../include/vga.h"

static ext2_superblock_t superblock;
static uint16_t block_buffer[2048]; /* 4KB */

static void mem_zero(void *dst, uint32_t n) {
    uint8_t *d = (uint8_t *)dst;
    while (n--) *d++ = 0;
}

static void ext2_read_inode(uint32_t inode_num, ext2_inode_t *inode_out) {
    uint32_t block_size = 1024 << superblock.s_log_block_size;
    uint32_t bg_block = superblock.s_first_data_block + 1;
    uint32_t *bg = (uint32_t *)block_buffer;
    uint32_t inode_table_block, inode_index, inode_offset, inode_block, offset_in_block;

    ata_read_sectors(bg_block * (block_size / 512), 1, block_buffer);
    inode_table_block = bg[2];
    inode_index = inode_num - 1;
    inode_offset = inode_index * (superblock.s_inode_size ? superblock.s_inode_size : 128);
    inode_block = inode_table_block + (inode_offset / block_size);
    offset_in_block = inode_offset % block_size;

    ata_read_sectors(inode_block * (block_size / 512), 2, block_buffer);
    {
        uint8_t *ptr = (uint8_t *)block_buffer + offset_in_block;
        unsigned int i;
        for (i = 0; i < sizeof(ext2_inode_t); i++) {
            ((uint8_t *)inode_out)[i] = ptr[i];
        }
    }
}

int ext2_format(uint32_t total_sectors) {
    uint32_t total_blocks = total_sectors / 8; /* 4KB = 8 sectors */
    ext2_superblock_t *sb = (ext2_superblock_t *)block_buffer;
    ext2_inode_t *inodes;
    ext2_inode_t *root;
    ext2_dir_entry_t *entry;

    vga_printf("Formatting drive to EXT2 (%u blocks)...\n", total_blocks);

    /* 1. 写入超级块 */
    mem_zero(block_buffer, 4096);
    sb->s_inodes_count = total_blocks;
    sb->s_blocks_count = total_blocks;
    sb->s_first_data_block = 0;
    sb->s_log_block_size = 2; /* 4096 bytes */
    sb->s_inode_size = 128;
    sb->s_magic = 0xEF53;
    sb->s_state = 1;
    ata_write_sectors(2, 2, block_buffer);

    /* 2. 写入 GDT */
    mem_zero(block_buffer, 4096);
    ((uint32_t *)block_buffer)[0] = 2; /* block bitmap */
    ((uint32_t *)block_buffer)[1] = 3; /* inode bitmap */
    ((uint32_t *)block_buffer)[2] = 4; /* inode table */
    ata_write_sectors(8, 2, block_buffer); /* 偏移 4096 = LBA 8 */

    /* 3. 写入 Inode Table */
    mem_zero(block_buffer, 4096);
    inodes = (ext2_inode_t *)block_buffer;
    root = (ext2_inode_t *)((uint8_t *)block_buffer + 128);
    root->i_mode = 0x41ED; /* 目录 */
    root->i_size = 4096;
    root->i_links_count = 2;
    root->i_block[0] = 12; /* 根目录数据在块 12 */
    ata_write_sectors(4 * 8, 4, block_buffer); /* 块 4 = LBA 32, 写 4KB */

    /* 4. 写入根目录数据 */
    mem_zero(block_buffer, 4096);
    entry = (ext2_dir_entry_t *)block_buffer;
    entry->inode = 2; entry->name_len = 1; entry->file_type = 2; entry->rec_len = 12;
    entry->name[0] = '.';
    
    entry = (ext2_dir_entry_t *)((uint8_t *)block_buffer + 12);
    entry->inode = 2; entry->name_len = 2; entry->file_type = 2; entry->rec_len = 4084;
    entry->name[0] = '.'; entry->name[1] = '.';

    ata_write_sectors(12 * 8, 8, block_buffer); /* 块 12 = LBA 96, 写 4KB */

    /* 5. 写入 lost+found 目录结构 (伪造 inode 11) */
    mem_zero(block_buffer, 4096);
    inodes = (ext2_inode_t *)block_buffer;
    root = (ext2_inode_t *)((uint8_t *)block_buffer + 128);
    inodes[0].i_mode = 0x41ED; /* Inode 11 被我们放在这里，由于整页都是 0，只改 inode 11 */
    /* 为了寻址方便，直接把整个 inode 结构体写到 Inode Table 块里 (这里仅作简化演示，实战中需精确偏移) */
    
    vga_printf("Format complete!\n");
    return 0;
}

int ext2_init(void) {
    ext2_superblock_t *sb;
    ata_read_sectors(2, 2, block_buffer);
    sb = (ext2_superblock_t *)block_buffer;
    if (sb->s_magic == 0xEF53) {
        superblock = *sb;
        vga_printf("EXT2: Filesystem detected!\n");
        return 0;
    }
    vga_printf("EXT2: Magic mismatch!\n");
    return -1;
}

void ext2_list_root(void) {
    uint32_t block_size = 1024 << superblock.s_log_block_size;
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

    ata_read_sectors(dir_block * (block_size / 512), 2, block_buffer);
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

/* ==================== 极简写文件/目录实现 ==================== */
/* 注意：此实现为了教学演示，直接硬编码分配块，未使用位图分配器 */

int ext2_create_file(const char *name, const char *content) {
    uint32_t block_size = 1024 << superblock.s_log_block_size;
    ext2_inode_t root_inode;
    ext2_inode_t new_inode; (void)new_inode;
    uint32_t dir_block;
    uint8_t *ptr;
    uint32_t offset = 0;
    ext2_dir_entry_t *entry;
    uint32_t name_len = 0;
    uint32_t i;

    /* 1. 读取根目录 Inode */
    ext2_read_inode(2, &root_inode);
    dir_block = root_inode.i_block[0];

    /* 2. 查找根目录中最后一个目录项的位置 */
    ata_read_sectors(dir_block * (block_size / 512), 2, block_buffer);
    ptr = (uint8_t *)block_buffer;
    while (offset < root_inode.i_size) {
        entry = (ext2_dir_entry_t *)(ptr + offset);
        if (entry->rec_len == 0) break;
        offset += entry->rec_len;
    }

    /* 3. 如果没有空间了，扩充根目录大小 */
    if (offset + 256 > root_inode.i_size) {
        vga_printf("No space in root dir.\n");
        return -1;
    }

    /* 4. 分配新 Inode 和数据块 (硬编码：根目录在 12，新文件依次从 13 开始) */
    /* 这里简单利用 Inode 13 作为第一个新文件，以此类推 */
    uint32_t new_inode_num = 13;
    uint32_t new_block = 13;

    /* 写入文件内容 */
    mem_zero(block_buffer, block_size);
    while (content[name_len]) name_len++;
    for (i = 0; i <= name_len; i++) {
        ((uint8_t *)block_buffer)[i] = content[i];
    }
    ata_write_sectors(new_block * (block_size / 512), 1, block_buffer);

    /* 5. 更新 Inode 表 */
    ext2_inode_t *inode_table = (ext2_inode_t *)block_buffer;
    ata_read_sectors(4 * 8, 1, block_buffer); // 读 Inode Table 第一扇区
    
    ext2_inode_t *target_inode = (ext2_inode_t *)((uint8_t *)inode_table + (new_inode_num - 1) * 128);
    target_inode->i_mode = 0x81A4; // 普通文件
    target_inode->i_size = name_len + 1;
    target_inode->i_links_count = 1;
    target_inode->i_block[0] = new_block;
    ata_write_sectors(4 * 8, 1, block_buffer);

    /* 6. 将新条目加到根目录的数据块中 */
    ext2_dir_entry_t *new_entry = (ext2_dir_entry_t *)(ptr + offset);
    new_entry->inode = new_inode_num;
    new_entry->name_len = name_len;
    new_entry->file_type = 1; // 1=普通文件
    new_entry->rec_len = 256; // 给它 256 字节长度
    for (i = 0; i < name_len; i++) {
        new_entry->name[i] = name[i];
    }
    new_entry->name[name_len] = 0;

    ata_write_sectors(dir_block * (block_size / 512), 2, block_buffer);
    
    return 0;
}

int ext2_create_dir(const char *name) {
    /* 同理，硬编码分配 Inode 14 和块 14 */
    uint32_t block_size = 1024 << superblock.s_log_block_size;
    ext2_inode_t root_inode;
    uint32_t dir_block;
    uint8_t *ptr;
    uint32_t offset = 0;
    ext2_dir_entry_t *entry;
    uint32_t name_len = 0;
    uint32_t i;

    ext2_read_inode(2, &root_inode);
    dir_block = root_inode.i_block[0];

    ata_read_sectors(dir_block * (block_size / 512), 2, block_buffer);
    ptr = (uint8_t *)block_buffer;
    while (offset < root_inode.i_size) {
        entry = (ext2_dir_entry_t *)(ptr + offset);
        if (entry->rec_len == 0) break;
        offset += entry->rec_len;
    }

    uint32_t new_inode_num = 14;
    uint32_t new_block = 14;

    ext2_dir_entry_t *new_entry = (ext2_dir_entry_t *)(ptr + offset);
    new_entry->inode = new_inode_num;
    while (name[name_len]) name_len++;
    new_entry->name_len = name_len;
    new_entry->file_type = 2;
    new_entry->rec_len = 256;
    for (i = 0; i < name_len; i++) new_entry->name[i] = name[i];

    ata_write_sectors(dir_block * (block_size / 512), 2, block_buffer);

    /* 更新 Inode Table */
    ext2_inode_t *inode_table = (ext2_inode_t *)block_buffer;
    ata_read_sectors(4 * 8, 1, block_buffer);
    ext2_inode_t *target_inode = (ext2_inode_t *)((uint8_t *)inode_table + (new_inode_num - 1) * 128);
    target_inode->i_mode = 0x41ED; // 目录
    target_inode->i_size = 4096;
    target_inode->i_links_count = 2;
    target_inode->i_block[0] = new_block;
    ata_write_sectors(4 * 8, 1, block_buffer);

    /* 为目录写入 . 和 .. */
    mem_zero(block_buffer, block_size);
    ext2_dir_entry_t *dot = (ext2_dir_entry_t *)block_buffer;
    dot->inode = new_inode_num; dot->name_len = 1; dot->rec_len = 12; dot->name[0] = '.';
    ext2_dir_entry_t *dotdot = (ext2_dir_entry_t *)(block_buffer + 12);
    dotdot->inode = 2; dotdot->name_len = 2; dotdot->rec_len = 4084; dotdot->name[0] = '.'; dotdot->name[1] = '.';
    ata_write_sectors(new_block * (block_size / 512), 1, block_buffer);

    return 0;
}
