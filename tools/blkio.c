/* blkio - freestanding aarch64 block-device IO + reboot helper for NovaLinux recovery.
 *
 * Runs via /lib/ld-musl-aarch64.so.1 /tmp/qeaf_blkio.so <cmd> ... (no chmod, no libc,
 * no dd/cat on the recovery rootfs). Pure binary on stdout for reads; all errors
 * go to stderr only so SSH stdout stays exact.
 *
 * Commands:
 *   blkio r <dev> <off> <len>        pread exact <len> bytes, write raw to stdout
 *   blkio w <dev> <off> <len>        read exact <len> bytes from stdin, pwrite +
 *                                    fsync + read-back memcmp verify at <off>
 *   blkio cat <path>                 sequential read(2) to stdout (sysfs/procfs/pstore)
 *   blkio wseq <path> <len>          sequential write(2) of <len> stdin bytes
 *   blkio ls <dir>                   list directory entries via getdents64
 *   blkio mount <src> <tgt> <type>   mount(2) syscall 40
 *   blkio mkdir <path>               mkdirat(2) syscall 34
 *   blkio reboot                     normal reboot (reboot(RB_AUTOBOOT))
 *   blkio recovery                   kernel restart with command "recovery"
 */
typedef unsigned long u64;
typedef long s64;

static inline s64 sys6(s64 n, u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) {
    register u64 x0 __asm__("x0") = a;
    register u64 x1 __asm__("x1") = b;
    register u64 x2 __asm__("x2") = c;
    register u64 x3 __asm__("x3") = d;
    register u64 x4 __asm__("x4") = e;
    register u64 x5 __asm__("x5") = f;
    register u64 x8 __asm__("x8") = (u64)n;
    __asm__ volatile("svc #0" : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5), "r"(x8)
                     : "memory");
    return (s64)x0;
}

#define SYS1(n,a) sys6((n),(u64)(a),0,0,0,0,0)
#define SYS3(n,a,b,c) sys6((n),(u64)(a),(u64)(b),(u64)(c),0,0,0)

static u64 slen(const char *s) { u64 n = 0; while (s[n]) n++; return n; }
static int seq(const char *a, const char *b) {
    for (u64 i = 0; a[i] || b[i]; i++) if (a[i] != b[i]) return 0;
    return 1;
}
static void err(const char *s) { SYS3(64, 2, (u64)s, slen(s)); }
static u64 parse_num(const char *s) {
    u64 v = 0, base = 10;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
    while (*s) {
        char c = *s++;
        unsigned d = (c >= '0' && c <= '9') ? (unsigned)(c - '0')
                   : (c >= 'a' && c <= 'f') ? (unsigned)(c - 'a' + 10) : 99u;
        if (d >= base) break;
        v = v * base + d;
    }
    return v;
}

#define CHUNK (64 * 1024)

static int do_read(const char *dev, u64 off, u64 len) {
    /* Zero global/.bss variables: keep a single R+E PT_LOAD segment, identical
     * to the proven rdram_static layout on the recovery kernel. */
    unsigned char *buf;
    s64 mp = sys6(222, 0, CHUNK, 3, 0x22, (u64)-1, 0);
    if (mp < 0) { err("mmap fail\n"); return 5; }
    buf = (unsigned char *)mp;
    s64 fd = sys6(56, (u64)-100, (u64)dev, 0, 0, 0, 0); /* openat O_RDONLY */
    if (fd < 0) { err("open read fail\n"); return 2; }
    u64 done = 0;
    while (done < len) {
        u64 n = len - done;
        if (n > CHUNK) n = CHUNK;
        s64 got = sys6(67, (u64)fd, (u64)buf, n, off + done, 0, 0); /* pread64 */
        if (got <= 0) { err("pread fail\n"); SYS1(57, fd); return 3; }
        u64 w = 0;
        while (w < (u64)got) {
            s64 wr = SYS3(64, 1, (u64)(buf + w), got - w); /* write(1) */
            if (wr <= 0) { err("stdout write fail\n"); SYS1(57, fd); return 4; }
            w += (u64)wr;
        }
        done += (u64)got;
    }
    SYS1(57, fd);
    return 0;
}

static int do_write(const char *dev, u64 off, u64 len) {
    unsigned char *buf, *chk;
    s64 mp = sys6(222, 0, 2 * CHUNK, 3, 0x22, (u64)-1, 0);
    if (mp < 0) { err("mmap fail\n"); return 5; }
    buf = (unsigned char *)mp;
    chk = (unsigned char *)(mp + CHUNK);
    s64 fd = sys6(56, (u64)-100, (u64)dev, 2, 0, 0, 0); /* openat O_RDWR */
    if (fd < 0) { err("open write fail\n"); return 2; }
    u64 done = 0;
    while (done < len) {
        u64 n = len - done;
        if (n > CHUNK) n = CHUNK;
        /* read exact chunk from stdin first */
        u64 got = 0;
        while (got < n) {
            s64 r = SYS3(63, 0, (u64)(buf + got), n - got); /* read(0) */
            if (r <= 0) { err("stdin short read\n"); SYS1(57, fd); return 6; }
            got += (u64)r;
        }
        u64 put = 0;
        while (put < n) {
            s64 w = sys6(68, (u64)fd, (u64)(buf + put), n - put, off + done + put, 0, 0); /* pwrite64 */
            if (w <= 0) { err("pwrite fail\n"); SYS1(57, fd); return 7; }
            put += (u64)w;
        }
        /* read-back verify this chunk */
        u64 voff = 0;
        while (voff < n) {
            s64 r = sys6(67, (u64)fd, (u64)chk, n - voff, off + done + voff, 0, 0);
            if (r <= 0) { err("verify pread fail\n"); SYS1(57, fd); return 8; }
            voff += (u64)r;
        }
        for (u64 i = 0; i < n; i++) {
            if (chk[i] != buf[i]) { err("verify mismatch\n"); SYS1(57, fd); return 9; }
        }
        done += n;
    }
    SYS1(82, fd); /* fsync */
    SYS1(57, fd);
    return 0;
}

static int do_cat(const char *path) {
    unsigned char *buf;
    s64 mp = sys6(222, 0, CHUNK, 3, 0x22, (u64)-1, 0);
    if (mp < 0) { err("mmap fail\n"); return 5; }
    buf = (unsigned char *)mp;
    s64 fd = sys6(56, (u64)-100, (u64)path, 0, 0, 0, 0);
    if (fd < 0) { err("open cat fail\n"); return 2; }
    for (;;) {
        s64 r = SYS3(63, (u64)fd, (u64)buf, CHUNK);
        if (r < 0) { err("read fail\n"); SYS1(57, fd); return 3; }
        if (r == 0) break;
        u64 w = 0;
        while (w < (u64)r) {
            s64 wr = SYS3(64, 1, (u64)(buf + w), (u64)r - w);
            if (wr <= 0) { SYS1(57, fd); return 4; }
            w += (u64)wr;
        }
    }
    SYS1(57, fd);
    return 0;
}

static int do_wseq(const char *path, u64 len) {
    unsigned char *buf;
    s64 mp = sys6(222, 0, CHUNK, 3, 0x22, (u64)-1, 0);
    if (mp < 0) { err("mmap fail\n"); return 5; }
    buf = (unsigned char *)mp;
    s64 fd = sys6(56, (u64)-100, (u64)path, 1, 0, 0, 0); /* O_WRONLY, no trunc */
    if (fd < 0) { err("open wseq fail\n"); return 2; }
    u64 done = 0;
    while (done < len) {
        u64 n = len - done;
        if (n > CHUNK) n = CHUNK;
        u64 got = 0;
        while (got < n) {
            s64 r = SYS3(63, 0, (u64)(buf + got), n - got);
            if (r <= 0) { err("stdin short\n"); SYS1(57, fd); return 6; }
            got += (u64)r;
        }
        u64 put = 0;
        while (put < n) {
            s64 w = SYS3(64, (u64)fd, (u64)(buf + put), n - put);
            if (w <= 0) { err("wseq write fail\n"); SYS1(57, fd); return 7; }
            put += (u64)w;
        }
        done += n;
    }
    SYS1(57, fd);
    return 0;
}

struct linux_dirent64 { u64 d_ino; s64 d_off; unsigned short d_reclen; unsigned char d_type; char d_name[]; };

static int do_ls(const char *path) {
    unsigned char *buf;
    s64 mp = sys6(222, 0, CHUNK, 3, 0x22, (u64)-1, 0);
    if (mp < 0) return 5;
    buf = (unsigned char *)mp;
    s64 fd = sys6(56, (u64)-100, (u64)path, 0x8000, 0, 0, 0); /* O_RDONLY|O_DIRECTORY */
    if (fd < 0) { err("open dir fail\n"); return 2; }
    for (;;) {
        s64 n = sys6(61, (u64)fd, (u64)buf, CHUNK, 0, 0, 0); /* getdents64 */
        if (n <= 0) break;
        s64 pos = 0;
        while (pos < n) {
            struct linux_dirent64 *d = (struct linux_dirent64 *)(buf + pos);
            const char *nm = d->d_name;
            int skip = (nm[0] == '.' && (nm[1] == 0 || (nm[1] == '.' && nm[2] == 0)));
            if (!skip) {
                SYS3(64, 1, (u64)nm, slen(nm));
                SYS3(64, 1, (u64)"\n", 1);
            }
            if (d->d_reclen == 0) break;
            pos += d->d_reclen;
        }
    }
    SYS1(57, fd);
    return 0;
}

int main_c(u64 *sp) {
    int argc = (int)sp[0];
    char **argv = (char **)(sp + 1);
    if (argc < 2) { err("usage: blkio r|w|cat|wseq|ls|mount|mkdir|reboot|recovery ...\n"); return 2; }
    const char *cmd = argv[1];
    if (seq(cmd, "r") && argc >= 5) return do_read(argv[2], parse_num(argv[3]), parse_num(argv[4]));
    if (seq(cmd, "w") && argc >= 5) return do_write(argv[2], parse_num(argv[3]), parse_num(argv[4]));
    if (seq(cmd, "cat") && argc >= 3) return do_cat(argv[2]);
    if (seq(cmd, "wseq") && argc >= 4) return do_wseq(argv[2], parse_num(argv[3]));
    if (seq(cmd, "ls") && argc >= 3) return do_ls(argv[2]);
    if (seq(cmd, "mount") && argc >= 5) {
        s64 rc = sys6(40, (u64)argv[2], (u64)argv[3], (u64)argv[4], 0, 0, 0);
        return rc < 0 ? (int)(-rc) : 0;
    }
    if (seq(cmd, "mkdir") && argc >= 3) {
        s64 rc = sys6(34, (u64)-100, (u64)argv[2], 0755, 0, 0, 0); /* mkdirat */
        return rc < 0 ? (int)(-rc) : 0;
    }
    if (seq(cmd, "reboot") || seq(cmd, "recovery")) {
        SYS1(81, 0); /* sync */
        /* reboot(magic1, magic2, cmd, arg): RB_AUTOBOOT=0x01234567 */
        if (seq(cmd, "recovery")) {
            sys6(142, 0xfee1dead, 672274793, 0x01234567, (u64)"recovery", 0, 0);
        } else {
            sys6(142, 0xfee1dead, 672274793, 0x01234567, 0, 0, 0);
        }
        err("reboot syscall returned\n");
        return 10;
    }
    err("bad args\n");
    return 2;
}

__asm__(
    ".global _start\n"
    "_start:\n"
    "\tmov x29, #0\n"
    "\tmov x30, #0\n"
    "\tmov x0, sp\n"
    "\tbl main_c\n"
    "\tmov x8, #94\n"
    "\tsvc #0\n"
);
