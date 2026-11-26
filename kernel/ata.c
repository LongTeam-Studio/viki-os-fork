#include "../include/ata.h"
#include "../include/port.h"
#include "../include/vga.h"

#define ATA_PRIMARY_DATA         0x1F0
#define ATA_PRIMARY_SECCOUNT     0x1F2
#define ATA_PRIMARY_LBA_LO       0x1F3
#define ATA_PRIMARY_LBA_MID      0x1F4
#define ATA_PRIMARY_LBA_HI       0x1F5
#define ATA_PRIMARY_DRIVE_HEAD   0x1F6
#define ATA_PRIMARY_STATUS_CMD   0x1F7

#define ATA_SR_BSY     0x80
#define ATA_SR_DRQ     0x08
#define ATA_CMD_READ_PIO 0x20
#define ATA_CMD_WRITE_PIO 0x30
#define ATA_CMD_IDENTIFY 0xEC

static int drive_present = 0;

/* 增加鲁棒性：带超时的等待，防止死锁 */
static int ata_wait_bsy(void) {
    uint32_t timeout = 1000000;
    while ((inb(ATA_PRIMARY_STATUS_CMD) & ATA_SR_BSY) && timeout > 0) {
        timeout--;
    }
    return timeout > 0 ? 0 : -1;
}

static int ata_wait_drq(void) {
    uint32_t timeout = 1000000;
    while (!(inb(ATA_PRIMARY_STATUS_CMD) & ATA_SR_DRQ) && timeout > 0) {
        timeout--;
    }
    return timeout > 0 ? 0 : -1;
}

void ata_init(void) {
    outb(ATA_PRIMARY_DRIVE_HEAD, 0xA0);
    outb(ATA_PRIMARY_SECCOUNT, 0);
    outb(ATA_PRIMARY_LBA_LO, 0);
    outb(ATA_PRIMARY_LBA_MID, 0);
    outb(ATA_PRIMARY_LBA_HI, 0);
    outb(ATA_PRIMARY_STATUS_CMD, ATA_CMD_IDENTIFY);

    uint8_t status = inb(ATA_PRIMARY_STATUS_CMD);
    if (status == 0) { drive_present = 0; return; }
    if (ata_wait_bsy() < 0) { drive_present = 0; return; }
    if (inb(ATA_PRIMARY_LBA_MID) != 0 || inb(ATA_PRIMARY_LBA_HI) != 0) {
        drive_present = 0; return;
    }
    if (ata_wait_drq() < 0) { drive_present = 0; return; }
    
    uint16_t i;
    for (i = 0; i < 256; i++) inw(ATA_PRIMARY_DATA);
    
    drive_present = 1;
    vga_puts("ATA: Primary Master initialized.\n");
}

int ata_drive_present(void) { return drive_present; }

void ata_read_sectors(uint32_t lba, uint8_t count, uint16_t *buffer) {
    if (!drive_present) return;
    if (ata_wait_bsy() < 0) return;
    
    outb(ATA_PRIMARY_DRIVE_HEAD, 0xE0 | ((lba >> 24) & 0x0F));
    outb(ATA_PRIMARY_SECCOUNT, count);
    outb(ATA_PRIMARY_LBA_LO, (uint8_t)lba);
    outb(ATA_PRIMARY_LBA_MID, (uint8_t)(lba >> 8));
    outb(ATA_PRIMARY_LBA_HI, (uint8_t)(lba >> 16));
    outb(ATA_PRIMARY_STATUS_CMD, ATA_CMD_READ_PIO);

    uint32_t i, j;
    for (i = 0; i < count; i++) {
        if (ata_wait_bsy() < 0) return;
        if (ata_wait_drq() < 0) return;
        for (j = 0; j < 256; j++) buffer[i * 256 + j] = inw(ATA_PRIMARY_DATA);
    }
}

void ata_write_sectors(uint32_t lba, uint8_t count, uint16_t *buffer) {
    if (!drive_present) return;
    if (ata_wait_bsy() < 0) return;
    
    outb(ATA_PRIMARY_DRIVE_HEAD, 0xE0 | ((lba >> 24) & 0x0F));
    outb(ATA_PRIMARY_SECCOUNT, count);
    outb(ATA_PRIMARY_LBA_LO, (uint8_t)lba);
    outb(ATA_PRIMARY_LBA_MID, (uint8_t)(lba >> 8));
    outb(ATA_PRIMARY_LBA_HI, (uint8_t)(lba >> 16));
    outb(ATA_PRIMARY_STATUS_CMD, ATA_CMD_WRITE_PIO);

    uint32_t i, j;
    for (i = 0; i < count; i++) {
        if (ata_wait_bsy() < 0) return;
        if (ata_wait_drq() < 0) return;
        for (j = 0; j < 256; j++) outw(ATA_PRIMARY_DATA, buffer[i * 256 + j]);
    }
}
