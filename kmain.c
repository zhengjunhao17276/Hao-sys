/*
 * kmain.c - 内核 C 入口（start.asm 的 _start 调用）
 * 初始化顺序：VGA → PMM → VMM → IDT/PIC → PCI → 驱动表
 * （pit → usb → keyboard → mouse → ata）→ VFS → 任务；
 * 每步依赖前一步，顺序不能乱。
 */

#include <stdint.h>
#include <stdbool.h>

#include "./include/driver/vga.h"
#include "./include/driver/block_dev.h"
#include "./include/syscall/idt.h"
#include "./include/driver/pic.h"
#include "./include/driver/ata.h"
#include "./include/driver/pci.h"
#include "./include/driver/driver.h"
#include "./include/syscall/syscall.h"
#include "./include/driver/speaker.h"
#include "./include/mm/pmm.h"
#include "./include/mm/vmm.h"
#include "./include/proc/task.h"
#include "./include/fs/fat.h"
#include "./include/fs/vfs.h"
#include "./include/lib/string.h"

/* ata0 块设备后端 */
static bool ata_blk_read(uint32_t lba, void* buf) { return ata_read_sector(lba, (uint8_t*)buf); }
static bool ata_blk_write(uint32_t lba, const void* buf) { return ata_write_sector(lba, (const uint8_t*)buf); }
static block_dev_t ata_block_dev = { "/dev/ata0", ata_blk_read, ata_blk_write, 0 };

/* ata1（同通道从盘）：文件系统识别测试/第二块盘 */
static bool ata_blk_read_slave(uint32_t lba, void* buf) { return ata_read_sector_slave(lba, (uint8_t*)buf); }
static bool ata_blk_write_slave(uint32_t lba, const void* buf) { return ata_write_sector_slave(lba, (const uint8_t*)buf); }
static block_dev_t ata_slave_block_dev = { "/dev/ata1", ata_blk_read_slave, ata_blk_write_slave, 0 };

/* @magic/info_addr 由 GRUB 传入；返回磁盘上是否有 FAT 文件系统。
 * 顺序依赖：PCI 扫描必须在 USB 之前（USB 控制器靠 PCI 发现）。 */
bool kinit(uint32_t magic, uint32_t info_addr) {
    (void)magic;   /* 启动日志已精简，魔数/地址不再展示 */
    vga_init();

    pmm_init(magic, info_addr);
    vmm_init();

    idt_init();
    pic_init();

    pci_init();

    /* 驱动表统一初始化：pit → usb → keyboard → mouse → ata */
    driver_init_all();

    bool fs_ready = false;
    if (ata_sector_count > 0) {          /* ata 驱动已探测填充 */
        ata_block_dev.sector_count = ata_sector_count;   /* IDENTIFY 容量 */
        vfs_register_device(&ata_block_dev);
        fs_ready = vfs_mount("/", "/dev/ata0") == 0;
    }

    /* 从盘（若有）：注册为 /dev/ata1，不自动挂载 */
    if (ata_slave_sector_count > 0) {
        ata_slave_block_dev.sector_count = ata_slave_sector_count;
        vfs_register_device(&ata_slave_block_dev);
    }

    task_init();

    return fs_ready;
}

/* 汇编实现的上下文切换 */
extern void switch_to_user(task_t* next);

/* 加载 /BIN/SHELL.BIN 并 iret 进 ring3。
 * 程序加载/地址空间建立全部交给 task_spawn_program（proc/exec.c），
 * 这里只负责最后的「自举用户态」：设 TSS.esp0、切 CR3、压 iret 帧。 */
static void load_and_run_shell(void) {

    /* 1. 加载器：定位文件 → 分配 → 映射进独立页目录 → 建立 READY 任务 */
    task_t* shell_task = task_spawn_program("/BIN/SHELL.BIN");
    if (!shell_task) {
        vga_write("[Shell] Failed to load /BIN/SHELL.BIN.\n");
        return;
    }

    /* 2. ⚠️ 必须让调度器知道真正在跑的是 shell。idle 保持 RUNNING 即可：
     * round-robin 只选 READY 任务，永远轮不到它（它也没有可执行代码）。
     * 之前 current_task 一直是 idle——裸 iret 进用户态后，int 0x80/IRQ
     * 入口的 mov [current_task],esp 会把 shell 的中断帧写进 idle 的 PCB。 */
    extern task_t* current_task;
    shell_task->state = TASK_RUNNING;
    current_task = shell_task;

    /* 3. iret 切换进用户态
     * a) 先设 TSS.esp0，否则用户态 int 0x80 用 esp0=0 压栈 → 页错误黑屏。
     *    用任务自己的内核栈（绝不能指向用户栈顶，否则中断帧踩坏用户栈）。
     * b) 切 CR3 到 shell 的独立页目录（256MB 区只映射在该目录）。
     *    ⚠️ 内核任务访问的物理内存都靠身份映射，切目录后内核照常可跑。
     * c) iret 帧：SS=0x23, ESP=栈顶, EFLAGS=0x200(IF=1), CS=0x1B, EIP=入口。 */
    task_set_kernel_stack(shell_task->kernel_esp0);
    vmm_switch_directory(shell_task->page_directory);

    __asm__ volatile (
        "movl %0, %%eax\n"
        "movl %1, %%edx\n"
        "cli\n"
        "pushl $0x23\n"
        "pushl %%edx\n"
        "pushl $0x200\n"
        "pushl $0x1B\n"
        "pushl %%eax\n"
        "iret\n"
        :
        : "r"(shell_task->user_entry), "r"(shell_task->user_stack_top)
        : "eax", "edx", "memory"
    );
    while (1) __asm__ volatile ("hlt");
}

/* start.asm 的 _start 调进来：kinit 后按文件系统是否就绪
 * 决定是否加载 Shell。 */
void kmain(uint32_t magic, uint32_t info_addr) {
    if(kinit(magic, info_addr)){
	load_and_run_shell();
    }
    else {
        vga_write("[Auto] No filesystem, skipping shell load.\n");
        while (1) __asm__ volatile ("hlt");   /* 修复：空闲时 HLT，别让 QEMU 宿主 CPU 100% */
    }
    /* 两个分支都不返回（load_and_run_shell 内部已 iret 进用户态） */
}
