# HaoOS 系统调用

用户态程序通过 `int 0x80` 进入内核。共有 47 个调用，调用号为 1-31 和 36-51。

## 调用约定

```
eax = 调用号
ebx / ecx / edx / esi = 参数
int $0x80
返回值在 eax
```

- 指针参数必须指向用户页，内核逐页校验；非法返回 `-EFAULT`
- 文件/权限类调用失败返回负 errno，定义见 `include/lib/errno.h`
- 其他调用失败返回 -1，成功返回 0 或实际数据
- 未知调用号打印警告并返回 -1

内联汇编示例：

```c
static int sys_write(const char *s) {
    int r;
    __asm__ volatile ("int $0x80" : "=a"(r) : "a"(3), "b"((unsigned int)s) : "memory");
    return r;
}
```

## 调用表

| 号 | 名称 | 参数 | 返回 |
|---:|---|---|---|
| 1 | SYS_PUTCHAR | ebx=字符 | 0 |
| 2 | SYS_GETCHAR | - | 键值（阻塞） |
| 3 | SYS_WRITE | ebx=字符串 | 0 / -1 |
| 4 | SYS_EXIT | ebx=状态码 | 不返回 |
| 5 | SYS_READ_SECT | ebx=LBA, ecx=512B 缓冲 | 0 成功 / 1 失败 |
| 6 | SYS_GETMOUSE | ebx=int32[3] | 0 / -1 |
| 7 | SYS_SET_CURSOR | ebx=行, ecx=列 | 0 |
| 8 | SYS_GET_CURSOR | - | (行<<16)\|列 |
| 9 | SYS_CLEAR | - | 0 |
| 10 | SYS_GET_SENS | - | 1~16 |
| 11 | SYS_SET_SENS | ebx=1~16 | 0 |
| 12 | SYS_GET_COLOR | - | 颜色属性字节 |
| 13 | SYS_SET_COLOR | ebx=颜色属性字节 | 0 |
| 14 | SYS_PROTECT | - | 0 |
| 15 | SYS_GET_PGLYPH | - | 字形码 |
| 16 | SYS_SET_PGLYPH | ebx=字形码 | 0 |
| 17 | SYS_WRITE_FILE | ebx=路径, ecx=数据, edx=长度 | 0 或负 errno |
| 18 | SYS_READ_FILE | ebx=路径, ecx=缓冲, edx=最大长度 | 字节数或负 errno |
| 19 | SYS_TASKS | - | 0 |
| 20 | SYS_GET_TIME | - | (时<<16)\|(分<<8)\|秒 |
| 21 | SYS_GET_DATE | - | ((年-2000)<<16)\|(月<<8)\|日 |
| 22 | SYS_DELETE_FILE | ebx=路径 | 0 或负 errno |
| 23 | SYS_UPTIME | - | 开机秒数 |
| 24 | SYS_MKDIR | ebx=路径 | 0 或负 errno |
| 25 | SYS_LIST | ebx=路径, ecx=目录项数组, edx=最大项数 | 项数或负 errno |
| 26 | SYS_YIELD | - | 返回值不可用 |
| 27 | SYS_USB_INFO | - | 0 |
| 28 | SYS_MOUNT | ebx=设备名, ecx=挂载点 | 0 或负 errno |
| 29 | SYS_UMOUNT | ebx=挂载点 | 0 或负 errno |
| 30 | SYS_DEVICES | - | 0 |
| 31 | SYS_GETKEY_NB | - | 键值 / -1（非阻塞） |
| 36 | SYS_READ_FILE_OFF | ebx=路径, ecx=偏移, edx=缓冲, esi=最大长度 | 字节数或负 errno |
| 37 | SYS_CURSOR | ebx=0 隐藏 / 1 显示 | 0 |
| 38 | SYS_GETUID | - | uid |
| 39 | SYS_GETGID | - | gid |
| 40 | SYS_GETEUID | - | euid |
| 41 | SYS_GETEGID | - | egid |
| 42 | SYS_SETUID | ebx=uid | 0 / -EPERM |
| 43 | SYS_SETGID | ebx=gid | 0 / -EPERM |
| 44 | SYS_STAT | ebx=路径, ecx=stat_info_t* | 0 或负 errno |
| 45 | SYS_CHMOD | ebx=路径, ecx=mode | 0 或负 errno |
| 46 | SYS_CHOWN | ebx=路径, ecx=uid, edx=gid | 0 或负 errno |
| 47 | SYS_POWEROFF | - | 不返回 |
| 48 | SYS_REBOOT | - | 不返回 |
| 49 | SYS_IDLE | - | 0（休眠到有输入） |
| 50 | SYS_SPAWN | ebx=路径 | 子进程 PID 或负 errno |
| 51 | SYS_GETPID | - | 当前 PID |

## 数据结构

### stat_info_t（16 字节，SYS_STAT 写入）

```c
typedef struct {
    uint16_t mode;    /* 类型位 + suid/sgid/sticky + rwxrwxrwx */
    uint16_t uid;
    uint16_t gid;
    uint32_t size;
    uint32_t mtime;   /* epoch 秒，0 表示无 */
} stat_info_t;
```

### fat_dirent_t（32 字节，SYS_LIST 返回）

```c
struct dirent {
    unsigned char  name[11];   /* 8.3 名，右补空格，如 "HELLO   TXT" */
    unsigned char  attributes; /* bit4 (0x10) = 目录 */
    unsigned char  nt_reserved;
    unsigned char  creation_time_tenths;
    unsigned short creation_time;
    unsigned short creation_date;
    unsigned short last_access_date;
    unsigned short cluster_high;
    unsigned short last_write_time;
    unsigned short last_write_date;
    unsigned short cluster_low;
    unsigned int   file_size;
};
```

- 首字节 `0x00` 表示目录结束，`0xE5` 表示已删除项
- `name` 是带空格填充的原始 8.3 名，需要自行转成可读名
- creation/access 字段被借用存 Unix 权限 meta（魔数 0x58）；取权限请用 SYS_STAT

## 方向键码

| 键 | 码 |
|---|---|
| 上 | 0x01 |
| 下 | 0x02 |
| 左 | 0x03 |
| 右 | 0x04 |

## 补充说明

- 权限：root(0) 全放行；其他用户按属主/组/其他位检查。读文件和列目录检查读权限，写/删/建目录检查父目录写权限，挂载/卸载仅 root。新建文件默认 0644，目录 0755。
- SYS_WRITE：最长 4096 字节，必须 NUL 结尾。
- SYS_WRITE_FILE：数据最长 64KB，已存在则覆盖。
- SYS_SPAWN：加载扁平二进制到独立地址空间（0x10000000），创建 READY 任务后立即返回，不阻塞。没有 fork/exec 继承，也没有 SYS_WAIT。
- SYS_IDLE / SYS_YIELD：可能切换到其他就绪任务；恢复时直接 iret 回用户态，返回值不可依赖。
- SYS_GETKEY_NB：非阻塞；方向键返回上表特殊码，不产生 ANSI 序列。
- SYS_GETMOUSE：只上报状态，不报事件；左键按下位置与抬起位置相同才算一次点击。
