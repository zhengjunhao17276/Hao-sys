# HaoOS 用户程序开发指南

本文说明如何编写 HaoOS 的用户态程序（Shell 或普通工具程序）。用户程序运行在 ring 3，只能通过 `int 0x80` 系统调用访问内核功能。

## 1. 程序格式与加载

- 程序是扁平二进制（不是 ELF），由 `task_spawn_program()` 从 FAT 加载
- 链接地址和加载地址都是 `0x10000000`，内核从文件开头执行
- 因此入口必须是文件的第一条指令。通常定义一个 naked 函数放在源文件最前面：

```c
__attribute__((naked)) void _entry(void) {
    __asm__ volatile ("jmp main");
}
```

- 加载器映射文件内容后，会从文件末尾开始清零，并额外映射 24 页（96KB）作为 `.bss`/堆空间
- 代码文件最大 64 页（256KB）
- 用户栈位于代码/BSS 之后，映射 2 页；初始 ESP = `stack_virt + 4KB`
- 每个用户进程有独立页目录；内核页不带 USER 位，ring 3 无法访问

## 2. 系统调用

约定：

```
eax = 调用号
ebx / ecx / edx / esi = 参数
int $0x80
返回值在 eax
```

封装示例：

```c
static void putchar(char c) {
    __asm__ volatile ("int $0x80" : : "a"(1), "b"((unsigned int)c) : "memory");
}

static int write_file(const char *name, const void *data, unsigned int len) {
    int r;
    __asm__ volatile ("int $0x80"
        : "=a"(r)
        : "a"(17), "b"((unsigned int)name),
          "c"((unsigned int)data), "d"(len)
        : "memory");
    return r;
}
```

完整调用号、参数和返回见 [syscalls.md](syscalls.md)。注意：

- 指针参数必须在用户页内，否则返回 `-EFAULT`
- 文件/权限类调用失败返回负 errno，其他调用失败返回 -1
- `SYS_YIELD` / `SYS_IDLE` 切换后直接返回用户态，返回值不可靠
- 没有 libc，需要自己实现输出和字符串函数（参考 `user/shell.c`、`user/hello.c`）

## 3. 键盘输入

- `SYS_GETCHAR`：阻塞取键，等待时内核 hlt，不占 CPU
- `SYS_GETKEY_NB`：非阻塞，无键返回 -1，适合事件循环
- 方向键不产生 ANSI 序列，返回特殊码：上 `0x01`、下 `0x02`、左 `0x03`、右 `0x04`
- 回车为 `'\n'` 或 `'\r'`，退格为 `'\b'`

## 4. 目录与文件元数据

- `SYS_LIST` 返回 32 字节 `fat_dirent_t` 数组；`name[11]` 是空格填充的 8.3 名，需要自行转换（去尾空格，扩展名加点）
- 首字节 `0x00` 表示目录结束，`0xE5` 表示已删除项
- 权限和属主用 `SYS_STAT` 读取，用 `SYS_CHMOD` / `SYS_CHOWN` 修改
- 文件名只支持 8.3 短名，大小写不敏感

## 5. 屏幕和鼠标

- VGA 文本模式 80x25，坐标 `(row, col)`
- 鼠标坐标 `x=0~79, y=0~24`，指针由内核绘制
- `SYS_GETMOUSE` 只返回状态，不报点击事件：记录左键按下位置，抬起时位置不变才算一次点击
- `SYS_PROTECT` 把当前光标位置设为只读边界；Shell 在打印提示符后调用，防止历史区域被覆盖

## 6. Shell 主循环

```c
while (1) {
    write("$ ");
    protect();
    len = readline(line, 128);
    execute(line);
}
```

- 纯键盘程序可用 `SYS_GETCHAR` 阻塞等键
- 需要响应鼠标的程序用 `SYS_GETKEY_NB` 轮询，无事件时调用 `SYS_IDLE` 休眠
- 超宽输入换行时要处理 VGA 滚动（参考 `shell.c` 的 `ensure_edit_space`）

## 7. 构建

Makefile 中用户程序的构建步骤：

```bash
gcc -m32 -ffreestanding -nostdlib -fno-stack-protector -mno-red-zone -O0 -MMD -MP \
    -c user/hello.c -o user/hello.o
ld -m elf_i386 -Ttext 0x10000000 -e _entry -o user/hello.elf user/hello.o
objcopy -O binary user/hello.elf user/hello.bin
```

`create_disk.sh` 和 `make_image.sh` 会把 `user/shell.bin`、`user/hello.bin` 写入 FAT 的 `/BIN/` 目录。

## 8. 新增用户程序

1. 参考 `user/hello.c` 编写源码，`_entry` 放在文件最前，结束时调用 `SYS_EXIT`
2. 在 `makefile` 增加编译、链接、objcopy 规则，并加入 `USER_BINS`
3. 在 `create_disk.sh`、`make_image.sh` 中把 `.bin` 写入 `/BIN/`
4. 重新构建镜像，在 Shell 中用 `run /bin/yourprog.bin` 启动（走 `SYS_SPAWN`）

多个用户程序可以并发运行；当前没有父进程等待机制（`SYS_WAIT` 未实现）。
