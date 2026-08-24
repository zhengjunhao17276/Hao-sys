/*
 * errno.h - 系统调用错误码（标准 Linux 值）
 * syscall 失败返回负 errno（如 -ENOENT），用户态取负后查表。
 * ⚠️ user/shell.c 的 errno_msg() 与此表保持同步。
 */
#ifndef ERRNO_H
#define ERRNO_H

#define EPERM       1   /* 操作不允许（非 root 挂载/卸载/chown、非属主 chmod 等） */
#define ENOENT      2   /* 文件或目录不存在 */
#define EIO         5   /* I/O 错误（FAT 读写失败等） */
#define ENXIO       6   /* 设备不存在或地址不存在 */
#define EACCES     13   /* 权限拒绝 */
#define EFAULT     14   /* 地址越界（非用户页） */
#define EBUSY      16   /* 资源忙（挂载表满等） */
#define EEXIST     17   /* 文件已存在 */
#define ENODEV     19   /* 设备不存在（mount 未知设备） */
#define ENOTDIR    20   /* 路径组件不是目录 */
#define EISDIR     21   /* 是目录（操作要求文件） */
#define EINVAL     22   /* 参数无效 */
#define ENOSPC     28   /* 设备无空间 */
#define ENOTEMPTY  39   /* 目录非空 */
#define ENOTSUP    95   /* 操作不支持（非 FAT 文件系统） */

#endif /* ERRNO_H */
