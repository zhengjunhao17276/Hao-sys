/*
 * rtc.c - CMOS RTC 实时时钟驱动（端口 0x70/0x71）
 * 时间默认以 BCD 存储（寄存器 B bit2 可切二进制模式，两者都支持）；
 * 读寄存器前要屏蔽 NMI（0x70 bit7），防读到撕裂值。
 */

#include "../include/driver/rtc.h"
#include "../include/driver/io.h"
#include "../include/driver/pic.h"
#include "../include/driver/usb.h"
#include <stdint.h>
#include <stdbool.h>

/* CMOS 端口 */
#define CMOS_ADDR 0x70   /* 地址/索引端口（写寄存器号） */
#define CMOS_DATA 0x71   /* 数据端口（读/写寄存器值） */

/* RTC 寄存器号 */
#define RTC_SECONDS 0x00
#define RTC_MINUTES 0x02
#define RTC_HOURS   0x04
#define RTC_DAY     0x07
#define RTC_MONTH   0x08
#define RTC_YEAR    0x09
#define RTC_CENTURY 0x32   /* 世纪寄存器（两位 BCD，如 20；部分 BIOS 无此寄存器） */
#define RTC_REG_B   0x0B   /* 状态/模式寄存器 B */

/* 寄存器 B 模式位 */
#define RTC_B_DM   0x04   /* Data Mode：0=BCD，1=二进制 */
#define RTC_B_24H  0x02   /* 0=12 小时制，1=24 小时制 */

/* 读 CMOS 寄存器：期间屏蔽 NMI，读完恢复 */
static uint8_t rtc_read_reg(uint8_t reg) {
    /* ⚠️ 修复：先等待 UIP（寄存器 A bit7）清除。
     * RTC 每秒有一个约 2ms 的更新窗口，期间所有时间寄存器
     * 都可能处于撕裂状态（年份读出 0x74 而非 0x26 这类怪值）。
     * 真机上不等待会读到中间态数据；QEMU 下偶尔也会复现。 */
    for (int i = 0; i < 10000; i++) {
        outb(CMOS_ADDR, 0x0A | 0x80);          /* 读寄存器 A，屏蔽 NMI */
        if (!(inb(CMOS_DATA) & 0x80)) break;    /* UIP=0：可以安全读取 */
    }
    outb(CMOS_ADDR, reg | 0x80);   /* 屏蔽 NMI */
    uint8_t v = inb(CMOS_DATA);
    outb(CMOS_ADDR, 0x00);         /* 恢复 NMI */
    return v;
}

static uint8_t bcd_to_bin(uint8_t v) {
    return (uint8_t)((v & 0x0F) + ((v >> 4) * 10));
}

/* 原始时间寄存器值 → 数值：二进制模式（B bit2=1）下值即二进制，否则 BCD */
static uint8_t rtc_decode(uint8_t raw, bool binary_mode) {
    return binary_mode ? raw : bcd_to_bin(raw);
}

/* 小时寄存器解析：12 小时制（B bit1=0）下 bit7 是 PM 标志，值域 1~12
 * 需转 24 小时制（12AM→0，PM→+12）。BCD/二进制由 binary_mode 决定。 */
static uint8_t rtc_decode_hour(uint8_t raw, bool binary_mode, bool hour24) {
    uint8_t h = rtc_decode(raw & 0x7F, binary_mode);   /* 去掉 PM 位 */
    if (hour24) return h;
    if (raw & 0x80) return (h == 12) ? 12 : (uint8_t)(h + 12);   /* PM */
    return (h == 12) ? 0 : h;                                     /* AM */
}

/* 单字段读取：先读寄存器 B 确定模式，再解析目标寄存器 */
static uint8_t rtc_get_field(uint8_t reg) {
    uint8_t b = rtc_read_reg(RTC_REG_B);
    bool bin = b & RTC_B_DM;
    uint8_t raw = rtc_read_reg(reg);
    if (reg == RTC_HOURS) return rtc_decode_hour(raw, bin, b & RTC_B_24H);
    return rtc_decode(raw, bin);
}

/* 一次性读取全部时间寄存器（防跨字段撕裂）。
 * 撕裂风险：UIP 等待只保证单次读安全，逐个读 6 个寄存器可能跨过
 * RTC 每秒更新边界（~2ms 窗口），读到“秒已进位、分/时未进位”的混合值。
 * 整组读法：等 UIP=0 → 连续读 6 个寄存器（6 次 inb 远小于窗口，
 * 正常不会被打断）→ 复查 UIP，若更新已开始则本次作废重试。
 * 返回 true=成功；out 按 {秒,分,时,日,月,年} 存**解析后**的二进制值
 * （自动处理 BCD/二进制模式与 12/24 小时制）。 */
static bool rtc_read_all(uint8_t out[6]) {
    for (int attempt = 0; attempt < 3; attempt++) {
        for (int i = 0; i < 10000; i++) {          /* 等 UIP 清除 */
            outb(CMOS_ADDR, 0x0A | 0x80);
            if (!(inb(CMOS_DATA) & 0x80)) break;
        }
        static const uint8_t regs[6] = { RTC_SECONDS, RTC_MINUTES, RTC_HOURS,
                                         RTC_DAY, RTC_MONTH, RTC_YEAR };
        for (int i = 0; i < 6; i++) {
            outb(CMOS_ADDR, regs[i] | 0x80);
            out[i] = inb(CMOS_DATA);
        }
        outb(CMOS_ADDR, 0x0A | 0x80);               /* 复查 UIP */
        if (!(inb(CMOS_DATA) & 0x80)) {
            uint8_t b = rtc_read_reg(RTC_REG_B);     /* 模式位不在更新窗口内 */
            bool bin = b & RTC_B_DM;
            bool h24 = b & RTC_B_24H;
            out[0] = rtc_decode(out[0], bin);
            out[1] = rtc_decode(out[1], bin);
            out[2] = rtc_decode_hour(out[2], bin, h24);
            out[3] = rtc_decode(out[3], bin);
            out[4] = rtc_decode(out[4], bin);
            out[5] = rtc_decode(out[5], bin);
            outb(CMOS_ADDR, 0x00);                  /* 恢复 NMI */
            return true;
        }
    }
    outb(CMOS_ADDR, 0x00);
    return false;
}

uint8_t rtc_get_seconds(void) { return rtc_get_field(RTC_SECONDS); }
uint8_t rtc_get_minutes(void) { return rtc_get_field(RTC_MINUTES); }
uint8_t rtc_get_hours(void)   { return rtc_get_field(RTC_HOURS); }
uint8_t rtc_get_day(void)     { return rtc_get_field(RTC_DAY); }
uint8_t rtc_get_month(void)   { return rtc_get_field(RTC_MONTH); }
uint8_t rtc_get_year(void)    { return rtc_get_field(RTC_YEAR); }

/* 整组读取（防跨字段撕裂），填充解析后的 6 字段 */
bool rtc_get_time(rtc_time_t* t) {
    uint8_t v[6];
    if (!t || !rtc_read_all(v)) return false;
    t->sec = v[0]; t->min = v[1]; t->hour = v[2];
    t->day = v[3]; t->month = v[4]; t->year = v[5];
    return true;
}

/* 打包时间：(时<<16)|(分<<8)|秒（整组读取防撕裂） */
uint32_t rtc_get_time_packed(void) {
    uint8_t t[6];
    if (!rtc_read_all(t)) return 0;
    return ((uint32_t)t[2] << 16)
         | ((uint32_t)t[1] << 8)
         | (uint32_t)t[0];
}

/* 打包日期：(年-2000)<<16 | 月<<8 | 日（整组读取防撕裂）
 * ⚠️ 两位数年份本身就是“年-2000”（如 26 即 2026），直接放高 16 位，
 * 不能再减 2000（会 uint32 下溢成 0xF84A → shell 显示 2074）。 */
uint32_t rtc_get_date_packed(void) {
    uint8_t t[6];
    if (!rtc_read_all(t)) return 0;
    return ((uint32_t)t[5] << 16)
         | ((uint32_t)t[4] << 8)
         | (uint32_t)t[3];
}

/* 公历 → 1970-01-01 起的天数（Howard Hinnant 算法），换算 epoch 用 */
static int64_t days_from_civil(int y, unsigned m, unsigned d) {
    y -= (int)(m <= 2);
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

/* 当前 RTC 时间 → epoch 秒（整组读取防撕裂） */
uint32_t rtc_get_epoch(void) {
    uint8_t t[6];
    if (!rtc_read_all(t)) return 0;
    uint32_t year = t[5];
    /* 世纪：优先用寄存器 0x32（有效值 19~21），否则回退 2000+两位数年份 */
    uint32_t full_year = 2000 + year;
    uint8_t century = rtc_get_field(RTC_CENTURY);
    if (century >= 19 && century <= 21) full_year = (uint32_t)century * 100 + year;
    uint32_t d = days_from_civil(full_year, t[4], t[3]);
    return d * 86400u
         + (uint32_t)t[2] * 3600u
         + (uint32_t)t[1] * 60u
         + (uint32_t)t[0];
}

/* ================= 周期中断：高频输入轮询节拍 ================= */

#define RTC_REG_A  0x0A   /* 速率/更新状态寄存器 */
#define RTC_REG_C  0x0C   /* 中断标志寄存器（读即清） */
#define RTC_B_PIE  0x40   /* 周期中断使能（寄存器 B bit6） */

/* 直接读写 CMOS（不做 UIP 等待）：仅用于寄存器 A/B/C——它们不受每秒
 * 更新窗口撕裂影响。时间寄存器仍走 rtc_read_reg 的 UIP 等待。 */
static uint8_t rtc_read_raw(uint8_t reg) {
    outb(CMOS_ADDR, reg | 0x80);   /* 屏蔽 NMI */
    uint8_t v = inb(CMOS_DATA);
    outb(CMOS_ADDR, 0x00);         /* 恢复 NMI */
    return v;
}

static void rtc_write_raw(uint8_t reg, uint8_t val) {
    outb(CMOS_ADDR, reg | 0x80);
    outb(CMOS_DATA, val);
    outb(CMOS_ADDR, 0x00);
}

/* 开启 RTC 周期中断并放行 IRQ8。
 * 动机：USB HID（键鼠）没有可用中断（UHCI 中断路径复杂且 QEMU 无 UHCI，
 * 无法验证），只能轮询。若把轮询挂在用户态事件循环上（readline 的
 * yield/idle 节拍），采样率被拉到 100Hz 且依赖用户程序是否在轮询——
 * 用户态一忙/一睡，USB 键鼠就停摆。这里用 RTC 周期节拍在内核侧搬运
 * USB 数据、顺便重绘光标，输入采集与用户态彻底解耦。
 * rate=6 → 32768 >> 5 = 1024Hz（USB HID 设备 bInterval 典型 1~10ms，
 * 1024Hz 已高于设备上报率，不会丢报）。PS/2 仍走 IRQ1/IRQ12，不依赖此。 */
void rtc_periodic_init(uint8_t rate) {
    uint8_t b = rtc_read_raw(RTC_REG_B);
    rtc_write_raw(RTC_REG_B, (uint8_t)(b | RTC_B_PIE));   /* 周期中断使能 */

    uint8_t a = rtc_read_raw(RTC_REG_A);
    /* 只改低 4 位 rate select，保留分频器位（4-6）不动 */
    rtc_write_raw(RTC_REG_A, (uint8_t)((a & 0xF0) | (rate & 0x0F)));

    (void)rtc_read_raw(RTC_REG_C);   /* 清可能已挂起的中断标志 */

    pic_mask_irq(8, false);          /* IRQ8 = RTC 周期中断（从片；级联 IRQ2 已开） */
}

/* IRQ8 处理：清标志 → 轮询 USB HID → EOI。
 * ⚠️ 必须先读寄存器 C 清 IRQF，否则 RTC 不再产生新的周期中断。
 * ⚠️ pic_send_eoi 对 irq>=8 会自动同时补发主片（走 IRQ2 级联）。 */
void rtc_periodic_handler(void) {
    (void)rtc_read_raw(RTC_REG_C);
    usb_poll();                      /* USB 键鼠数据 + 光标重绘（无设备时为空转） */
    pic_send_eoi(8);
}
