/*
 * pit.c - 8254 PIT 定时器 + 抢占式调度时钟源
 * IRQ0 驱动调度；内核态抢占安全性由 irqlock 保证（持锁期间 IF=0）。
 */

#include "../include/driver/pit.h"
#include "../include/driver/pic.h"
#include "../include/driver/io.h"
#include "../include/proc/task.h"

/* 时间片：用户任务最多连续运行 TIME_SLICE_TICKS 个 tick（100Hz 下 30ms） */
#define TIME_SLICE_TICKS 3

/* 开机以来的 tick 计数 */
static volatile uint32_t pit_ticks = 0;

/* pit_init 实际配置的频率（uptime 换算用） */
static uint32_t pit_hz = 0;

void pit_init(uint32_t freq_hz) {
    pit_hz = freq_hz;

    /* 计数初值 = 时钟频率 1193182Hz / 目标频率 */
    uint32_t divisor = 1193182 / freq_hz;
    if (divisor < 2) divisor = 2;          /* 上限 ~596KHz */
    if (divisor > 65535) divisor = 65535;  /* 下限 ~18Hz */

    /* 命令字 0x36：通道 0，先写低字节再写高字节，模式 3（方波），二进制 */
    outb(0x43, 0x36);
    outb(0x40, divisor & 0xFF);
    outb(0x40, (divisor >> 8) & 0xFF);
}

uint32_t pit_get_ticks(void) {
    return pit_ticks;
}

/* 自开机秒数：tick 计数 / 实际频率。单调递增，不受 RTC 时间修改影响
 * （旧实现用 RTC 差值，改时间会跳变甚至 uint32 下溢）。 */
uint32_t pit_get_uptime_sec(void) {
    return (pit_hz ? pit_get_ticks() / pit_hz : 0);
}

void pit_tick_handler(int from_user) {
    pit_ticks++;

    /* ⚠️ 先发 EOI：schedule() 切换走后本函数不会返回，
     * 宏尾部（call 之后）的 EOI 永远不会执行 → PIC 卡死。 */
    pic_send_eoi(0);

    /* ⚠️ 只在「用户态被打断」时抢占。若从内核态打断用户任务（syscall 中途），
     * 保存下来的是同特权级的 3 字 iret 帧（无 SS/ESP）；而 switch_to_user
     * 恢复时按跨特权级的 5 字帧 iret → 弹出垃圾 ESP/SS → #GP。
     * 实测：spawn 子进程后 shell 在 SYS_IDLE 内核循环里被 PIT 打断、切走再
     * 切回就崩（以前没别的就绪任务，schedule 直接返回，问题被掩盖）。
     * 内核态代码靠 irqlock（IF=0）自我保护，不在这里抢。 */
    if (from_user && current_task && current_task->is_user) {
        current_task->ticks_used++;
        if (current_task->ticks_used >= TIME_SLICE_TICKS) {
            current_task->ticks_used = 0;
            schedule();   /* 时间片用尽，抢占切换 */
        }
    }
}
