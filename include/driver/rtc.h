/*
 * rtc.h - CMOS RTC 实时时钟驱动接口（电池供电，关机也走时）
 */

#ifndef RTC_H
#define RTC_H

#include <stdint.h>
#include <stdbool.h>

/* ---- 时间读取 ---- */
uint8_t rtc_get_seconds(void);   /* 秒 0~59 */
uint8_t rtc_get_minutes(void);   /* 分 0~59 */
uint8_t rtc_get_hours(void);     /* 时 0~23 */
uint8_t rtc_get_day(void);       /* 日 1~31 */
uint8_t rtc_get_month(void);     /* 月 1~12 */
uint8_t rtc_get_year(void);      /* 年（两位数，如 26） */

/* 整组读取（一次读齐，防跨字段撕裂）：解析后的二进制值，
 * 小时已转 24 小时制。返回 true=成功。组合字段用这个，别用 6 个 getter。 */
typedef struct {
    uint8_t sec;    /* 0~59 */
    uint8_t min;    /* 0~59 */
    uint8_t hour;   /* 0~23 */
    uint8_t day;    /* 1~31 */
    uint8_t month;  /* 1~12 */
    uint8_t year;   /* 两位数，如 26 */
} rtc_time_t;
bool rtc_get_time(rtc_time_t* t);

/* 打包时间：(时<<16)|(分<<8)|秒 */
uint32_t rtc_get_time_packed(void);

/* 打包日期：(年-2000)<<16 | 月<<8 | 日 */
uint32_t rtc_get_date_packed(void);

/* 当前时间 → epoch 秒 */
uint32_t rtc_get_epoch(void);

/* ---- 周期中断（用作高频输入轮询节拍）---- */
/* 开启 RTC 周期中断并放行 IRQ8。rate 与频率：freq = 32768 >> (rate-1)，
 * rate=6 → 1024Hz。用于在内核侧搬运 USB HID 数据（USB 无中断可用）。 */
void rtc_periodic_init(uint8_t rate);

/* IRQ8 处理：清中断标志 → 轮询 USB HID → EOI */
void rtc_periodic_handler(void);

#endif
