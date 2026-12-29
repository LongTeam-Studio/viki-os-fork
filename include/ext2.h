#ifndef EXT2_H
#define EXT2_H
#include <stdint.h>

typedef struct {
    uint32_t s_inodes_count; uint32_t s_blocks_count; uint32_t s_r_blocks_count;
    uint32_t s_free_blocks_count; uint32_t s_free_inodes_count; uint32_t s_first_data_block;
    uint32_t s_log_block_size; uint32_t s_log_frag_size; uint32_t s_blocks_per_group;
    uint32_t s_frags_per_group; uint32_t s_inodes_per_group; uint32_t s_mtime;
    uint32_t s_wtime; uint16_t s_mnt_count; uint16_t s_max_mnt_count;
    uint16_t s_magic; uint16_t s_state; uint16_t s_errors; uint16_t s_minor_rev_level;
    uint32_t s_lastcheck; uint32_t s_checkinterval; uint32_t s_creator_os;
    uint32_t s_rev_level; uint16_t s_def_resuid; uint16_t s_def_resgid;
    uint32_t s_first_ino; uint16_t s_inode_size;
} __attribute__((packed)) ext2_superblock_t;

typedef struct {
    uint16_t i_mode; uint16_t i_uid; uint32_t i_size; uint32_t i_atime;
    uint32_t i_ctime; uint32_t i_mtime; uint32_t i_dtime; uint16_t i_gid;
    uint16_t i_links_count; uint32_t i_blocks; uint32_t i_flags; uint32_t i_osd1;
    uint32_t i_block[15];
} __attribute__((packed)) ext2_inode_t;

typedef struct {
    uint32_t inode; uint16_t rec_len; uint8_t name_len; uint8_t file_type; char name[255];
} __attribute__((packed)) ext2_dir_entry_t;

int ext2_format(uint32_t total_sectors);
int ext2_init(void);
void ext2_list_root(void);

/* 新增接口 */
int ext2_create_file(const char *name, const char *content);
int ext2_write_file(uint32_t ino, uint32_t offset, const void *buf, uint32_t len);
void ext2_truncate(uint32_t ino);
int ext2_create_file_at(uint32_t parent_ino, const char *name, uint32_t mode);
uint32_t ext2_lookup_in_dir(uint32_t parent_ino, const char *name);
int ext2_unlink(uint32_t parent_ino, const char *name);
int ext2_rmdir(uint32_t parent_ino, const char *name);
int ext2_create_dir(const char *name);
int ext2_create_dir_at(uint32_t parent_ino, const char *name, uint32_t mode);
uint32_t ext2_get_inode_by_name(const char *name);
void ext2_cat(uint32_t inode_num);
void ext2_read_inode(uint32_t inode_num, ext2_inode_t *inode_out);
int ext2_read_file(uint32_t inode_num, uint8_t *out_buf, uint32_t max_size);
uint32_t ext2_dir_lookup(uint32_t dir_ino, const char *name, uint32_t name_len);
uint32_t ext2_lookup_path(const char *path);
int ext2_read_range(uint32_t ino, uint32_t offset, uint8_t *buf, uint32_t len);
int ext2_dir_next(uint32_t dir_ino, uint32_t *offset_io,
                  char *name_out, uint32_t *ino_out, uint8_t *type_out);

#endif
