/*
 * vfs.h - 虚拟文件系统：挂载表 + 路径路由
 * 路径前缀路由到不同 FAT 实例，shell 可挂载/卸载 USB 盘（Unix 式挂载）。
 */

#ifndef VFS_H
#define VFS_H

#include "../driver/block_dev.h"
#include "fat.h"

#define VFS_MAX_MOUNTS 8
#define VFS_MAX_DEVS   8

/* 挂载表项：一个挂载点对应一个内嵌 FAT 实例 */
typedef struct {
    const char* mount_point;   /* "/"、"/usb" 等 */
    const block_dev_t* dev;
    fat_fs_t fs;               /* 内嵌 FAT 实例 */
    bool mounted;
} vfs_mount_t;

/* 注册块设备（ata0 启动时、usb0 MSC 探测到时） */
bool vfs_register_device(const block_dev_t* dev);
/* 挂载：dev_name 匹配已注册设备 → fat_mount → 占槽位；
 * 成功返回 0，失败返回负 errno */
int vfs_mount(const char* point, const char* dev_name);
int vfs_umount(const char* point);
/* 路径解析：最长前缀匹配挂载点；subpath 输出剥离前缀后的相对路径
 * （根目录或空 → subpath=NULL）；无匹配/失败返回 NULL */
fat_fs_t* vfs_resolve(const char* path, const char** subpath);
/* 打印设备与挂载表（devices 命令用，内核态 vga 输出） */
void vfs_print_devices(void);

/* 虚拟 /dev 目录：枚举已注册设备生成伪目录项（devfs 简化版）。
 * 返回项数（≤max）；每个条目 name=设备名去 "/dev/" 前缀（8.3 补空格）、
 * attributes=0x20（文件）、file_size=扇区数×512。 */
uint32_t vfs_list_devices(fat_dirent_t* entries, uint32_t max);

/* 虚拟 /mnt 目录：列出所有已挂载的非根挂载点（挂载点最后一段，
 * 属性=目录）。挂载了就出现、卸载就消失。 */
uint32_t vfs_list_mount_points(fat_dirent_t* entries, uint32_t max);

#endif
