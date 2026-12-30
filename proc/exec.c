/*
 * exec.c - 用户程序加载器
 *
 * 把一个 FAT 上的用户程序（扁平二进制，链接在 USER_CODE_VIRT）加载进
 * 「独立地址空间」并建立一个 READY 用户任务。原先是 kmain 里
 * load_and_run_shell 的私有逻辑，抽出来供两处复用：
 *   1) 开机自举加载 /BIN/SHELL.BIN（kmain 调用后 iret 进用户态）
 *   2) SYS_SPAWN 运行期加载第二个（第 N 个）用户程序（shell 的 run 命令）
 *
 * 地址空间约定（每个用户任务一份独立页目录）：
 *   0x10000000  USER_CODE_VIRT   代码 + .bss
 *   stack_virt  = code_virt + code_pages*4KB
 * 内核身份映射覆盖 0..128MB（PDE 0..31），用户区落在 256MB（PDE 64）
 * 之外，天然与内核不冲突。
 */

#include "../include/proc/task.h"
#include "../include/mm/pmm.h"
#include "../include/mm/vmm.h"
#include "../include/fs/vfs.h"
#include "../include/fs/fat.h"
#include "../include/lib/string.h"
#include <stdint.h>
#include <stdbool.h>

/* 用户程序首选基址（内核未建页表的区域） */
#define USER_CODE_VIRT   0x10000000u
/* .bss 预留页数：扁平二进制不含 .bss，必须额外映射并清零，否则
 * 程序访问静态大缓冲会 #PF（shell 自己就有 64KB 级静态缓冲） */
#define USER_BSS_PAGES   24u
/* 代码页上限（保险丝：>256KB 直接拒绝） */
#define USER_MAX_FILE_PAGES 64u
#define USER_STACK_PAGES 2u
/* 加载时在「当前页目录」里的临时连续映射区（写文件内容用，
 * 因为物理页乱序分配，不能按物理地址连续写） */
#define LOAD_TMP_VIRT    0x20000000u
/* 单任务可登记的用户页上限（与 task_t.user_virt_pages 一致） */
#define USER_MAX_VIRT_PAGES 96u

/* 从完整路径取 8.3 名前的主干做任务名（去目录、去扩展名） */
static void name_from_path(const char* path, char* out, uint32_t cap) {
    const char* base = path;
    for (const char* q = path; *q; q++)
        if (*q == '/' || *q == '\\') base = q + 1;

    uint32_t i = 0;
    while (base[i] && base[i] != '.' && i < cap - 1) {
        char c = base[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');   /* 任务名统一大写 */
        out[i] = c;
        i++;
    }
    if (i == 0) {                       /* 空名兜底 */
        const char* d = "PROG";
        for (i = 0; i < cap - 1 && d[i]; i++) out[i] = d[i];
    }
    out[i] = '\0';
}

/* 统一清理：解除用户目录内的映射、销毁目录、释放所有物理页 */
static void spawn_cleanup(uint32_t* dir, uint32_t code_virt, uint32_t code_pages,
                          uint32_t stack_virt, uint32_t stack_pages,
                          const uint32_t* phys, uint32_t nphys) {
    if (dir) {
        for (uint32_t i = 0; i < code_pages; i++)
            vmm_unmap_page(dir, code_virt + i * 0x1000);
        for (uint32_t i = 0; i < stack_pages; i++)
            vmm_unmap_page(dir, stack_virt + i * 0x1000);
        vmm_destroy_directory(dir);
    }
    for (uint32_t i = 0; i < nphys; i++)
        pmm_free_page((void*)phys[i]);
}

/* 加载并在独立地址空间建立 READY 用户任务。失败返回 NULL（资源已清理） */
task_t* task_spawn_program(const char* vfs_path) {
    if (!vfs_path) return NULL;

    /* 1. 定位文件（经 VFS，支持挂载点/子目录） */
    const char* sub = NULL;
    fat_fs_t* fs = vfs_resolve(vfs_path, &sub);
    if (!fs) return NULL;
    fat_dirent_t entry;
    if (!fat_find_file(fs, sub, &entry)) return NULL;

    /* 2. 计算页数：文件页 + .bss 预留页 */
    uint32_t file_pages = (entry.file_size + 4095) / 4096;
    if (file_pages == 0) file_pages = 1;
    if (file_pages > USER_MAX_FILE_PAGES) return NULL;
    uint32_t code_pages = file_pages + USER_BSS_PAGES;
    uint32_t stack_pages = USER_STACK_PAGES;

    uint32_t code_virt = USER_CODE_VIRT;
    uint32_t stack_virt = code_virt + code_pages * 0x1000;

    /* 3. 物理页一次性分配（代码页在前，栈页在后） */
    uint32_t total = code_pages + stack_pages;
    uint32_t phys[USER_MAX_FILE_PAGES + USER_BSS_PAGES + USER_STACK_PAGES];
    uint32_t nphys = 0;
    for (uint32_t i = 0; i < total; i++) {
        uint32_t p = (uint32_t)pmm_alloc_page();
        if (!p) {
            for (uint32_t j = 0; j < nphys; j++) pmm_free_page((void*)phys[j]);
            return NULL;
        }
        phys[nphys++] = p;
    }

    /* 4. 独立页目录（复制内核 PDE，内核页无 USER 位 → 用户态不可及） */
    uint32_t* dir = vmm_create_directory();
    if (!dir) {
        for (uint32_t j = 0; j < nphys; j++) pmm_free_page((void*)phys[j]);
        return NULL;
    }

    /* 5. 映射代码页（含 .bss）+ 栈页到用户目录，全部 PAGE_USER */
    uint32_t mapped_code = 0, mapped_stack = 0;
    bool ok = true;
    for (uint32_t i = 0; i < code_pages; i++) {
        if (!vmm_map_page(dir, code_virt + i * 0x1000, phys[i], PAGE_WRITE | PAGE_USER)) { ok = false; break; }
        mapped_code = i + 1;
    }
    if (ok) {
        for (uint32_t i = 0; i < stack_pages; i++) {
            uint32_t idx = code_pages + i;
            if (!vmm_map_page(dir, stack_virt + i * 0x1000, phys[idx], PAGE_WRITE | PAGE_USER)) { ok = false; break; }
            mapped_stack = i + 1;
        }
    }
    if (!ok) {
        spawn_cleanup(dir, code_virt, mapped_code, stack_virt, mapped_stack, phys, nphys);
        return NULL;
    }

    /* 6. 把文件内容写进代码物理页。
     * ⚠️ 物理页乱序分配，必须先在「当前页目录」按连续虚拟地址临时映射，
     * 写完后解除（内核身份映射能访问所有物理页，PTE 本身也够得着）。 */
    uint32_t* cur = vmm_get_current_directory();
    bool tmp_ok = true;
    for (uint32_t i = 0; i < code_pages; i++) {
        if (!vmm_map_page(cur, LOAD_TMP_VIRT + i * 0x1000, phys[i], PAGE_WRITE)) { tmp_ok = false; break; }
    }
    if (!tmp_ok) {
        /* 先撤掉已建立的临时映射，再走统一清理 */
        for (uint32_t i = 0; i < code_pages; i++) {
            if (vmm_get_phys_addr(cur, LOAD_TMP_VIRT + i * 0x1000))
                vmm_unmap_page(cur, LOAD_TMP_VIRT + i * 0x1000);
        }
        spawn_cleanup(dir, code_virt, code_pages, stack_virt, stack_pages, phys, nphys);
        return NULL;
    }

    uint32_t loaded = fat_load_file(fs, &entry, (void*)LOAD_TMP_VIRT, entry.file_size);
    /* ⚠️ .bss 清零必须从「文件末尾字节」开始，而不是从 file_pages 页边界：
     * 扁平二进制的 .bss 常常从最后一个文件页内部开始（实测 SHELL.BIN
     * file_size=0x7188，.bss 在 0x100071a0，同属第 7 页）。只清 file_pages
     * 起的整页会漏掉这一页尾部 → 真机上 .bss 是未初始化垃圾（QEMU 内存
     * 开机为零才没暴露）。这里把 [file_size, code_pages*4KB) 全部清零。 */
    uint32_t zero_from = entry.file_size;
    uint32_t zero_to   = code_pages * 0x1000u;
    if (zero_from < zero_to)
        memset((void*)(LOAD_TMP_VIRT + zero_from), 0, zero_to - zero_from);

    for (uint32_t i = 0; i < code_pages; i++)
        vmm_unmap_page(cur, LOAD_TMP_VIRT + i * 0x1000);

    if (loaded != entry.file_size) {
        spawn_cleanup(dir, code_virt, code_pages, stack_virt, stack_pages, phys, nphys);
        return NULL;
    }

    /* 7. 建立用户任务（页目录归它所有） */
    char name[32];
    name_from_path(vfs_path, name, sizeof(name));

    task_t* task = task_create_user_dir(name, dir, (void*)code_virt, (void*)stack_virt);
    if (!task) {
        spawn_cleanup(dir, code_virt, code_pages, stack_virt, stack_pages, phys, nphys);
        return NULL;
    }

    /* 8. 登记用户页，退出时由 free_task 逐一 unmap + 释放 */
    for (uint32_t i = 0; i < code_pages && task->user_virt_count < USER_MAX_VIRT_PAGES; i++)
        task->user_virt_pages[task->user_virt_count++] = code_virt + i * 0x1000;
    for (uint32_t i = 0; i < stack_pages && task->user_virt_count < USER_MAX_VIRT_PAGES; i++)
        task->user_virt_pages[task->user_virt_count++] = stack_virt + i * 0x1000;

    return task;
}
