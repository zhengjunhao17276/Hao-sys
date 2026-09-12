/*
 * hello.c - 第二个用户程序（示例）
 *
 * 用来验证 SYS_SPAWN 路径：被内核加载进「独立地址空间」、与 shell
 * 并发调度、跑完正常退出。构建产物 user/hello.bin 打包为 /BIN/HELLO.BIN，
 * 在 shell 里 `run /bin/hello.bin` 即可运行。
 *
 * 无 libc：所有输出/让出/退出都走 int 0x80。
 */

#define SYS_PUTCHAR 1
#define SYS_WRITE   3
#define SYS_EXIT    4
#define SYS_YIELD   26
#define SYS_GETPID  51

/* ---- 引导入口 ---- */
/* 裸机约定：内核按扁平二进制加载、跳到文件开头（0x10000000）执行，
 * 所以 _entry 必须是本文件里「第一个」函数 → 落在文件最前。 */
__attribute__((naked)) void _entry(void) {
    __asm__ volatile ("jmp main");
}

static void putchar(char c) {
    __asm__ volatile ("int $0x80" : : "a"(SYS_PUTCHAR), "b"((unsigned int)c) : "memory");
}

static void write(const char* s) {
    __asm__ volatile ("int $0x80" : : "a"(SYS_WRITE), "b"((unsigned int)s) : "memory");
}

/* 让出 CPU：让 shell 等其他任务也能跑，证明并发而非阻塞式等待 */
static void yield(void) {
    __asm__ volatile ("int $0x80" : : "a"(SYS_YIELD) : "memory");
}

static int getpid(void) {
    int r;
    __asm__ volatile ("int $0x80" : "=a"(r) : "a"(SYS_GETPID) : "memory");
    return r;
}

static void exit_now(int st) {
    __asm__ volatile ("int $0x80" : : "a"(SYS_EXIT), "b"((unsigned int)st) : "memory");
    for (;;) { }   /* 理论不可达 */
}

static void print_num(int n) {
    char buf[12];
    int i = 0;
    if (n == 0) { putchar('0'); return; }
    if (n < 0) { putchar('-'); n = -n; }
    while (n > 0 && i < 11) { buf[i++] = (char)('0' + n % 10); n /= 10; }
    while (i > 0) putchar(buf[--i]);
}

void main(void) {
    write("[hello] started, pid=");
    print_num(getpid());
    write("\n");

    for (int i = 1; i <= 5; i++) {
        write("[hello] tick ");
        print_num(i);
        write("\n");
        for (volatile unsigned int j = 0; j < 3000000u; j++) { }   /* 忙等：被 PIT 抢占 */
        yield();
    }

    write("[hello] bye\n");
    exit_now(0);
}
