#ifndef PORT_H
#define PORT_H
#include <stdint.h>
void outb(uint16_t port, uint8_t val);
uint8_t inb(uint16_t port);
void outw(uint16_t port, uint16_t val);
uint16_t inw(uint16_t port);
void serial_init(void);
void serial_putc(char c);
#endif
