# HaoOS

从零实现的 i686 裸机操作系统：Multiboot 引导、保护模式、分页、中断、抢占式多任务、FAT 文件系统和用户态 Shell。没有使用现成内核代码。

## 功能

- 启动链：Multiboot -> 保护模式 -> VGA -> 物理内存 -> 分页 -> 进入用户态
- 多任务：PIT 100Hz 时钟，30ms 时间片，内核/用户任务混排，TSS 切栈
- 多进程：每个用户进程独立页目录；SYS_SPAWN 可在运行期加载并并发运行多个程序
- 驱动：PS/2 键鼠、ATA PIO（主/从盘）、PCI 扫描、UHCI USB（HID 键盘、Mass Storage）、RTC、蜂鸣器
- 文件系统：FAT12/16/32 读写，支持子目录和 8.3 短名（FAT32 未实测）；非 FAT 文件系统只识别不挂载
- 权限：uid/gid/euid/egid，文件 mode 存于 FAT 目录项借用字段，支持 stat/chmod/chown
- 用户态 Shell：行编辑、历史、鼠标点击定位光标、设置界面
- 电源：shutdown / reboot
- 系统调用：int 0x80，完整列表见 [doc/syscalls.md](doc/syscalls.md)

## 构建与运行

依赖：gcc（-m32）、nasm、binutils、QEMU。

```bash
./run.sh                 # 编译 + 打包 + 启动 QEMU
./run.sh --no-build      # 跳过编译
./run.sh --no-run        # 只构建不启动
```

手动构建：

```bash
make -j8 CC="gcc -m32" LD="ld" OBJCOPY="objcopy"
./make_boot.sh
./make_image.sh
qemu-system-i386 -hda HaoOS.img -display curses
```

产物：

- `kernel.elf`：内核
- `user/shell.bin`、`user/hello.bin`：用户程序
- `disk.img`：开发用 FAT16 盘，配 `-kernel kernel.elf` 启动
- `HaoOS.img`：单文件启动镜像（MBR + 内核 + FAT16 根文件系统）

## 目录结构

```
start/      Multiboot 入口汇编
kmain.c     内核入口与初始化
mm/         物理内存（pmm）+ 分页（vmm）
syscall/    IDT + int 0x80 分发
proc/       任务调度、上下文切换、用户程序加载
driver/     VGA / 键盘 / 鼠标 / ATA / PCI / USB / RTC / PIT / 蜂鸣器
boot/       MBR 引导器（stage1 + stage2）
fs/         FAT、VFS、文件系统识别
lib/        内核字符串函数
user/       shell.c、hello.c
include/    头文件
doc/        系统调用与 Shell 开发文档
```

## Shell 命令

```
ls [-l] <path>    列目录        cat <file>        显示文件
cd <path>        切换目录       pwd               当前目录
mkdir <path>     建目录         rm <path>         删文件/空目录
save <file> <txt> 写文件        stat <file>       文件元数据
chmod <mode> <f>  改权限        chown <uid> <f>   改属主
id                当前凭据      setuid/setgid     切换用户/组
mount/umount      挂载/卸载     devices           设备与挂载表
run <path>        加载并运行用户程序（并发）
settings          设置界面      time/uptime       时间与开机时长
clear/help        清屏/帮助     shutdown/reboot   关机/重启
```

## 已知限制

- 内核态不可抢占，只有用户态任务会被 PIT 抢占
- USB 驱动未在 QEMU/真机验证（QEMU 无 UHCI 控制器）
- 无 SYS_WAIT，子进程退出不通知父进程，也没有退出码传递
- 非 FAT 文件系统只识别，不可读写
- FAT 目录项时间戳字段被借用来存 Unix 权限 meta

## 文档

- [doc/syscalls.md](doc/syscalls.md)：系统调用接口
- [doc/shell-developer-guide.md](doc/shell-developer-guide.md)：用户程序开发指南

## License

MIT
