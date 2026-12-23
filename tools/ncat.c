/* ncat - minimal file dumper for the NovaLinux phone rootfs.
 *
 * The native userspace has no cat/ls/dd, so pulling a frame or a log off the
 * device over ssh has no way to read a file. This is a freestanding aarch64
 * binary (openat/read/write only) that copies its first argument to stdout.
 *
 *   ncat /opt/state/debug/frame.ppm > frame.ppm
 *
 * Build: aarch64-linux-gnu-gcc-12 -nostdlib -static -Os -o ncat ncat.c
 */
static inline long sc4(long n, long a, long b, long c, long d)
{
    register long x8 __asm__("x8") = n;
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    __asm__ volatile("svc #0"
                     : "+r"(x0)
                     : "r"(x8), "r"(x1), "r"(x2), "r"(x3)
                     : "memory");
    return x0;
}

/* The entry point must capture the initial stack pointer before the compiler
 * has a chance to build a frame for a C function. */
__asm__(".global _start\n"
        "_start:\n"
        "mov x0, sp\n"
        "b start_c\n");

void start_c(long *sp)
{
    long argc = sp[0];
    char **argv = (char **)(sp + 1);
    if (argc < 2)
        sc4(94, 1, 0, 0, 0); /* exit(1) */

    long fd = sc4(56, -100 /* AT_FDCWD */, (long)argv[1], 0 /* O_RDONLY */, 0);
    if (fd < 0)
        sc4(94, 2, 0, 0, 0);

    static char buf[16384];
    for (;;) {
        long n = sc4(63, fd, (long)buf, sizeof(buf), 0); /* read */
        if (n <= 0)
            break;
        long off = 0;
        while (off < n) {
            long w = sc4(64, 1, (long)buf + off, n - off, 0); /* write */
            if (w <= 0)
                break;
            off += w;
        }
    }
    sc4(94, 0, 0, 0, 0); /* exit(0) */
}
