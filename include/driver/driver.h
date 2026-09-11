/*
 * driver.h - 驱动注册与统一初始化框架
 * 解决「加驱动要改 kmain」：驱动注册进表，按依赖顺序统一初始化。
 * 注册顺序 = 初始化顺序（依赖在前）：pit → usb → rtc → keyboard → mouse → ata。
 */

#ifndef DRIVER_H
#define DRIVER_H

#include <stdint.h>
#include <stdbool.h>

/* 驱动描述：init 返回 true=成功接管 */
typedef struct {
    const char* name;        /* 驱动名（调试/展示用） */
    bool (*init)(void);      /* 初始化函数（统一签名的包装） */
} driver_t;

#define DRIVER_MAX 16        /* 动态注册槽上限 */

/* 注册驱动（必须在 driver_init_all 之前调用） */
void driver_register(const driver_t* d);

/* 按注册顺序初始化全部驱动（内置表 → 动态注册），返回成功个数 */
uint32_t driver_init_all(void);

#endif
