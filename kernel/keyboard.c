#include "../include/keyboard.h"
#include "../include/port.h"

#define KBD_DATA 0x60

#define BUF_SIZE 128
static volatile char buf[BUF_SIZE];
static volatile int head = 0, tail = 0;
volatile uint32_t kbd_irq_count = 0;
volatile uint8_t  kbd_last_sc   = 0;

/* 扫描码集 1，按下时的 ASCII */
static const char keymap[128] = {
    0,  27, '1','2','3','4','5','6','7','8','9','0','-','=','\b',
    '\t','q','w','e','r','t','y','u','i','o','p','[',']','\n',
    0,  'a','s','d','f','g','h','j','k','l',';','\'','`',
    0,  '\\','z','x','c','v','b','n','m',',','.','/',
    0,  '*', 0,  ' ',
};
static const char shifted_keymap[128] = {
    0,  27, '!','@','#','$','%','^','&','*','(',')','_','+','\b',
    '\t','Q','W','E','R','T','Y','U','I','O','P','{','}','\n',
    0,  'A','S','D','F','G','H','J','K','L',':','"','~',
    0,  '|','Z','X','C','V','B','N','M','<','>','?',
    0,  '*', 0,  ' ',
};
static int shift_down = 0;

void keyboard_irq(void) {
    kbd_irq_count++;
    uint8_t sc = inb(KBD_DATA);
    kbd_last_sc = sc;
    /* ★ Shift down/up —— 必须在 &0x80 检查前（up 是 0xAA/0xB6 带 0x80 位） */
    if (sc == 0x2A || sc == 0x36) { shift_down = 1; return; }
    if (sc == 0xAA || sc == 0xB6) { shift_down = 0; return; }
    if (sc & 0x80) return;              /* 松键忽略 */
    if (sc >= 128) return;
    char c = (shift_down ? shifted_keymap : keymap)[sc];
    if (!c) return;
    int next = (head + 1) % BUF_SIZE;
    if (next == tail) return;           /* 满，丢 */
    buf[head] = c;
    head = next;
}

int keyboard_getchar(void) {
    if (head == tail) return -1;
    char c = buf[tail];
    tail = (tail + 1) % BUF_SIZE;
    return c;
}

void keyboard_init(void) {
    head = tail = 0;
}
