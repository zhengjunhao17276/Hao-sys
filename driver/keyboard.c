/*
 * keyboard.c - 统一键盘驱动（PS/2 中断 + USB 轮询）
 * 扫描码 → ASCII 转换（Make < 0x80，Break = Make + 0x80）；
 * 方向键转为特殊码（0x01-0x04）返回，由 shell 行编辑处理。
 */

#include "../include/driver/keyboard.h"
#include "../include/driver/pic.h"
#include "../include/driver/vga.h"
#include "../include/driver/io.h"
#include "../include/driver/usb.h"
#include "../include/driver/mouse.h"
#include <stdint.h>
#include <stdbool.h>

bool shift_pressed = false;      /* Shift 键是否被按下 */
bool caps_lock = false;          /* Caps Lock 是否锁定 */

#define PS2_BUFFER_SIZE 64       /* 环形缓冲区大小 */
static volatile uint8_t ps2_buffer[PS2_BUFFER_SIZE];  /* 扫描码缓冲区 */
static volatile uint16_t ps2_head = 0;   /* 读取位置（消费者索引） */
static volatile uint16_t ps2_tail = 0;   /* 写入位置（生产者索引） */

/* 扫描码 → ASCII 映射（非 Shift，IBM PC/AT Set 1） */
static const char normal_map[128] = {
    [0x01] = 0x1B,              /* Esc */
    [0x02] = '1', [0x03] = '2', [0x04] = '3', [0x05] = '4',
    [0x06] = '5', [0x07] = '6', [0x08] = '7', [0x09] = '8',
    [0x0A] = '9', [0x0B] = '0', [0x0C] = '-', [0x0D] = '=',
    [0x0E] = '\b',              /* Backspace */
    [0x0F] = '\t',              /* Tab */
    [0x10] = 'q', [0x11] = 'w', [0x12] = 'e', [0x13] = 'r',
    [0x14] = 't', [0x15] = 'y', [0x16] = 'u', [0x17] = 'i',
    [0x18] = 'o', [0x19] = 'p', [0x1A] = '[', [0x1B] = ']',
    [0x1C] = '\n',              /* Enter */
    [0x1D] = 0,                 /* Left Ctrl */
    [0x1E] = 'a', [0x1F] = 's', [0x20] = 'd', [0x21] = 'f',
    [0x22] = 'g', [0x23] = 'h', [0x24] = 'j', [0x25] = 'k',
    [0x26] = 'l', [0x27] = ';', [0x28] = '\'', [0x29] = '`',
    [0x2A] = 0,                 /* Left Shift */
    [0x2B] = '\\',
    [0x2C] = 'z', [0x2D] = 'x', [0x2E] = 'c',
    [0x2F] = 'v', [0x30] = 'b', [0x31] = 'n', [0x32] = 'm',
    [0x33] = ',', [0x34] = '.', [0x35] = '/',
    [0x36] = 0,                 /* Right Shift */
    [0x37] = '*',               /* PrtSc/SysRq */
    [0x38] = 0,                 /* Left Alt */
    [0x39] = ' ',               /* Space */
};

/* Shift 状态映射：字母大写、数字变符号 */
static const char shift_map[128] = {
    [0x01] = 0x1B,              /* Esc */
    [0x02] = '!', [0x03] = '@', [0x04] = '#', [0x05] = '$',
    [0x06] = '%', [0x07] = '^', [0x08] = '&', [0x09] = '*',
    [0x0A] = '(', [0x0B] = ')', [0x0C] = '_', [0x0D] = '+',
    [0x0E] = '\b',              /* Backspace */
    [0x0F] = '\t',              /* Tab */
    [0x10] = 'Q', [0x11] = 'W', [0x12] = 'E', [0x13] = 'R',
    [0x14] = 'T', [0x15] = 'Y', [0x16] = 'U', [0x17] = 'I',
    [0x18] = 'O', [0x19] = 'P', [0x1A] = '{', [0x1B] = '}',
    [0x1C] = '\n',
    [0x1D] = 0,                 /* Left Ctrl */
    [0x1E] = 'A', [0x1F] = 'S', [0x20] = 'D', [0x21] = 'F',
    [0x22] = 'G', [0x23] = 'H', [0x24] = 'J', [0x25] = 'K',
    [0x26] = 'L', [0x27] = ':', [0x28] = '"', [0x29] = '~',
    [0x2A] = 0,                 /* Left Shift */
    [0x2B] = '|',
    [0x2C] = 'Z', [0x2D] = 'X', [0x2E] = 'C',
    [0x2F] = 'V', [0x30] = 'B', [0x31] = 'N', [0x32] = 'M',
    [0x33] = '<', [0x34] = '>', [0x35] = '?',
    [0x36] = 0,                 /* Right Shift */
    [0x37] = '*',
    [0x38] = 0,                 /* Left Alt */
    [0x39] = ' ',
};


/* 大小写：Shift 与 Caps Lock 是 XOR 关系，非字母不受影响 */
static char apply_caps_lock(char c) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
        bool want_upper = shift_pressed ^ caps_lock;  /* XOR */
        if (want_upper) {
            if (c >= 'a' && c <= 'z') c = c - 'a' + 'A';
        } else {
            if (c >= 'A' && c <= 'Z') c = c - 'A' + 'a';
        }
    }
    return c;
}


/* 扫描码转 ASCII；0 = 修饰键/释放事件。副作用：更新 shift/caps 状态 */
static char ps2_scancode_to_ascii(uint8_t sc) {
    if (sc & 0x80) {
        /* bit 7 = 1 → 按键释放事件 */
        uint8_t key = sc & 0x7F;
        if (key == 0x2A || key == 0x36) {
            shift_pressed = false;  /* Left/Right Shift 释放 */
        }
        return 0;
    }

    if (sc == 0x2A || sc == 0x36) {
        shift_pressed = true;       /* Shift 按下 */
        return 0;
    }

    if (sc == 0x3A) {               /* Caps Lock 切换 */
        caps_lock = !caps_lock;
        return 0;
    }

    const char *map = shift_pressed ? shift_map : normal_map;
    char c = 0;
    if (sc < sizeof(normal_map)) {
        c = map[sc];
    }

    if (c) c = apply_caps_lock(c);
    return c;
}


/* IRQ1 中断处理：扫描码入环形缓冲后发 EOI（中断上下文，只能碰 volatile） */
void keyboard_irq_handler(void) {
    /* ⚠️ 0x60/0x64 键盘鼠标共用，两个坑：
     * 1) getchar 的排空循环（cli 下）可能已把 FIFO 清空，盲读得垃圾
     *    ——先查 bit0(OBF) 有数据才读；
     * 2) 鼠标字节也会置 OBF——再用 bit5(AUX)=0 排除鼠标。
     * 鼠标字节归 IRQ12，本 handler 只吃键盘。 */
    uint8_t st = inb(0x64);
    if ((st & 0x01) && !(st & 0x20)) {
        uint8_t sc = inb(0x60);
        uint16_t next_tail = (ps2_tail + 1) % PS2_BUFFER_SIZE;
        if (next_tail != ps2_head) {
            ps2_buffer[ps2_tail] = sc;
            ps2_tail = next_tail;
        }
    }
    pic_send_eoi(1);
}

extern void usb_keyboard_init(void);
extern bool usb_keyboard_has_char(void);
extern char usb_keyboard_get_char(void);
extern void usb_keyboard_poll(void);


/* 清掉启动残留的按键事件；PS/2 已被 BIOS 初始化，只需清缓冲 */
void keyboard_init(void) {
    ps2_head = ps2_tail = 0;
    shift_pressed = false;
    caps_lock = false;

    /* 清空 PS/2 控制器输出缓冲 */
    while (inb(0x64) & 0x01) (void)inb(0x60);

    usb_keyboard_init();

    /* IRQ1 键盘中断驱动：扫描码由 keyboard_irq_handler 入环形缓冲，
     * 等待按键时 sti;hlt 由 IRQ1 即时唤醒（不再依赖 PIT 轮询）。
     * pic_init 已开 IRQ1，这里再兜底确保一次。 */
    pic_mask_irq(1, false);
}


/* 非阻塞取键：有键立即返回键值（含方向键特殊码 0x01-0x04），无键返回 -1。
 * 优先取环形缓冲（IRQ1 已填充，也兼容阻塞版排空残留）；缓冲空时兜底直接
 * 轮询 0x64/0x60 端口：
 *   bit5（AUX）= 鼠标字节 → 喂鼠标解析器（保状态最新）
 *   bit0（OBF）= 键盘字节 → 转 ASCII 返回
 * 一次只处理一个字节（非阻塞，TUI 事件循环每轮调一次）。 */
char keyboard_get_char_nb(void) {
    /* 先查环形缓冲（IRQ 或上次轮询残留） */
    if (ps2_head != ps2_tail) {
        uint8_t sc = ps2_buffer[ps2_head];
        ps2_head = (ps2_head + 1) % PS2_BUFFER_SIZE;
        if (!(sc & 0x80)) {
            switch (sc) {
                case 0x48: return 0x01;   /* Up */
                case 0x50: return 0x02;   /* Down */
                case 0x4B: return 0x03;   /* Left */
                case 0x4D: return 0x04;   /* Right */
                default: break;
            }
        }
        char c = ps2_scancode_to_ascii(sc);
        if (c) return c;
        return -1;   /* 修饰键/释放事件，无字符 */
    }

    /* USB 键盘（非阻塞轮询） */
    usb_keyboard_poll();
    if (usb_keyboard_has_char()) {
        char c = usb_keyboard_get_char();
        if (c) return c;
        return -1;
    }

    /* 轮询 PS/2 输出缓冲：先查状态寄存器 */
    uint8_t st = inb(0x64);
    if (st & 0x20) {
        /* 鼠标数据 → 喂解析器 */
        mouse_feed_byte(inb(0x60));
        return -1;
    }
    if (st & 0x01) {
        uint8_t sc = inb(0x60);
        if (!(sc & 0x80)) {
            switch (sc) {
                case 0x48: return 0x01;   /* Up */
                case 0x50: return 0x02;   /* Down */
                case 0x4B: return 0x03;   /* Left */
                case 0x4D: return 0x04;   /* Right */
                default: break;
            }
        }
        char c = ps2_scancode_to_ascii(sc);
        if (c) return c;
    }
    return -1;
}

/* PS/2 或 USB 是否有按键待处理 */
bool keyboard_have_key(void) {
    if (ps2_head != ps2_tail) return true;
    return usb_keyboard_has_char();
}

/* 阻塞取键：先 PS/2 缓冲，再轮询 USB，都没有就 sti;hlt 等中断唤醒 */
char keyboard_get_char(void) {
    while (1) {
        if (ps2_head != ps2_tail) {
            uint8_t sc = ps2_buffer[ps2_head];
            ps2_head = (ps2_head + 1) % PS2_BUFFER_SIZE;

            /* 方向键：↑↓ 翻历史、←→ 移动光标（标准终端语义）。
             * 返回 0x01-0x04 特殊码，与 ASCII 控制码不冲突：
             * 0x03/0x04 是 ETX/EOT，扫描码映射里没有键会产生它们。 */
            if (!(sc & 0x80)) {
                switch (sc) {
                    case 0x48: return 0x01;   /* Up → 历史上翻 */
                    case 0x50: return 0x02;   /* Down → 历史下翻 */
                    case 0x4B: return 0x03;   /* ← → 光标左移 */
                    case 0x4D: return 0x04;   /* → → 光标右移 */
                    default: break;
                }
            }

            /* 转 ASCII（同时更新 shift/caps 状态） */
            char c = ps2_scancode_to_ascii(sc);
            if (c) return c;
            continue;

        } else {
            usb_keyboard_poll();
        }

        if (usb_keyboard_has_char()) {
            char c = usb_keyboard_get_char();
            if (c) return c;
        }

        /* 等待按键：sti;hlt 休眠，中断唤醒（不用忙等）。
         * ⚠️ IRQ1 键盘中断已开启：扫描码由 keyboard_irq_handler 存进环形
         * 缓冲、随即读走 0x60（OBF 被清）——所以唤醒条件**必须**同时看
         * 环形缓冲（ps2_head != ps2_tail），只看 0x64 状态位会永远 hlt。
         * 0x64 状态位保留为兜底（IRQ 未及时投递时）；USB 键盘是轮询型，
         * 一并作为唤醒条件。IRQ12 鼠标字节喂解析器、IRQ0 时钟也都能唤醒。
         * 本函数在 syscall 上下文（IF=0），sti 只开这段休眠窗口；期间内核
         * 态也可被 IRQ0 抢占——任务主动等待，恢复后继续循环，无副作用。 */
        while (ps2_head == ps2_tail &&
               !(inb(0x64) & 0x21) &&          /* bit0=键盘 / bit5=鼠标 数据 */
               !usb_keyboard_has_char()) {
            __asm__ volatile ("sti");
            __asm__ volatile ("hlt");
            __asm__ volatile ("cli");
            usb_keyboard_poll();
        }
        /* 读空 PS/2 输出缓冲区的所有可用字节。
         *
         * ⚠️ 键盘和鼠标共用 0x60 数据口，分流顺序至关重要：
         *   状态寄存器 bit0（OBF）= 输出缓冲有数据，键盘鼠标都会置位！
         *   bit5（AUX）        = 这字节是鼠标数据。
         * 所以必须**先查 bit5（鼠标）再查 bit0（键盘）**——
         * 否则鼠标字节会被 bit0 抢先当成扫描码，产生乱字符。
         * （旧实现就犯了这个错：鼠标移动 → 屏幕上冒字符） */
        for (;;) {
            uint8_t st = inb(0x64);
            if (st & 0x20) {
                /* 鼠标数据 → 喂给鼠标协议解析器 */
                mouse_feed_byte(inb(0x60));
            } else if (st & 0x01) {
                /* 键盘数据 → 扫描码入环形缓冲 */
                uint8_t sc = inb(0x60);
                uint16_t next_tail = (ps2_tail + 1) % PS2_BUFFER_SIZE;
                if (next_tail != ps2_head) {
                    ps2_buffer[ps2_tail] = sc;
                    ps2_tail = next_tail;
                }
            } else {
                break;
            }
        }
    }
}
