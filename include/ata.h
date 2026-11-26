#ifndef ATA_H
#define ATA_H
#include <stdint.h>

void ata_init(void);
void ata_read_sectors(uint32_t lba, uint8_t count, uint16_t *buffer);
void ata_write_sectors(uint32_t lba, uint8_t count, uint16_t *buffer);
int ata_drive_present(void);

#endif
