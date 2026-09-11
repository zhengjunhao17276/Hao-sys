/*
 * driver.c - 驱动注册表与统一初始化
 * 内置驱动表把 kmain 里散落的硬编码 init 调用收拢到这里；
 * 新驱动 = 写驱动文件 + 在表里加一行（或运行时 driver_register）。
 */

#include "../include/driver/driver.h"
#include "../include/driver/pit.h"
#include "../include/driver/pic.h"
#include "../include/driver/usb.h"
#include "../include/driver/keyboard.h"
#include "../include/driver/mouse.h"
#include "../include/driver/ata.h"
#include "../include/driver/rtc.h"

/* ---- 驱动包装：把带参/void 的原始 init 统一成 bool(void) ---- */

static bool pit_drv_init(void) {
    /* 100Hz 抢占时钟：须在 PIC 重映射之后初始化并取消 IRQ0 屏蔽 */
    pit_init(100);
    pic_mask_irq(0, false);
    return true;
}

static bool usb_drv_init(void) {
    /* 内部通过 PCI 发现 UHCI（class 0x0C/0x03）；无控制器则空跑 */
    usb_init();
    return true;
}

static bool rtc_drv_init(void) {
    /* RTC 周期中断 = 1024Hz 高频输入轮询节拍（USB HID 无中断可用，详见
     * rtc.c）。**只有真的存在 USB HID 时才开**：PS/2 键鼠走 IRQ1/IRQ12
     * 中断、不需要轮询，没 USB 就白付 1kHz 中断开销。须在 usb 之后。 */
    if (usb_hid_active()) {
        rtc_periodic_init(6);
    }
    return true;
}

static bool keyboard_drv_init(void) { keyboard_init(); return true; }
static bool mouse_drv_init(void)    { mouse_init();    return true; }

static bool ata_drv_init(void) {
    /* 探测主/从盘，填充 ata_sector_count / ata_slave_sector_count
     * （VFS 注册与挂载由 kmain 依据这两个全局完成） */
    return ata_init(true);
}

/* 内置驱动表：注册顺序 = 初始化顺序（依赖在前，顺序不能乱） */
static const driver_t builtin_drivers[] = {
    { "pit",      pit_drv_init },
    { "usb",      usb_drv_init },
    { "rtc",      rtc_drv_init },
    { "keyboard", keyboard_drv_init },
    { "mouse",    mouse_drv_init },
    { "ata",      ata_drv_init },
};
#define BUILTIN_COUNT (sizeof(builtin_drivers) / sizeof(builtin_drivers[0]))

/* 动态注册槽（供将来模块化驱动追加） */
static const driver_t* extra_drivers[DRIVER_MAX];
static uint32_t extra_count = 0;

void driver_register(const driver_t* d) {
    if (!d || !d->init || extra_count >= DRIVER_MAX) return;
    extra_drivers[extra_count++] = d;
}

uint32_t driver_init_all(void) {
    uint32_t ok = 0;
    for (uint32_t i = 0; i < BUILTIN_COUNT; i++) {
        if (builtin_drivers[i].init()) ok++;
    }
    for (uint32_t i = 0; i < extra_count; i++) {
        if (extra_drivers[i]->init()) ok++;
    }
    return ok;
}
