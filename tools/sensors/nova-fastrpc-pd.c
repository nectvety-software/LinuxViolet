/* Open FastRPC static process sensorspd via libadsprpc.so (dlopen).
 * Runs inside Bionic chroot (/opt/ssc) via /system/bin/linker64.
 */
#include <stdint.h>
#include <stdio.h>
#include <dlfcn.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv) {
    void *lib = dlopen("libadsprpc.so", RTLD_NOW);
    if (!lib) {
        fprintf(stderr, "dlopen libadsprpc.so failed: %s\n", dlerror());
        return 2;
    }
    int (*remote_handle_open)(const char *, uint32_t *) = dlsym(lib, "remote_handle_open");
    int (*remote_handle_close)(uint32_t) = dlsym(lib, "remote_handle_close");
    if (!remote_handle_open || !remote_handle_close) {
        fprintf(stderr, "dlsym remote_handle_open/close failed\n");
        return 2;
    }
    fprintf(stderr, "argc=%d argv0=%s argv1=%s argv2=%s argv3=%s\n", argc,
            argv[0] ? argv[0] : "", argc > 1 ? argv[1] : "",
            argc > 2 ? argv[2] : "", argc > 3 ? argv[3] : "");
    /* linker64 keeps binary path in argv[1] when invoked as linker64 <bin> ... */
    int off = (argc > 1 && argv[1] && strstr(argv[1], "nova-fastrpc-pd")) ? 2 : 1;
    const char *uri = (argc > off && argv[off] && strcmp(argv[off], "magic") != 0) ? argv[off]
                      : "'\":;./\\createstaticpd:sensorspd";
    if (strcmp(uri, "plain") == 0) uri = "createstaticpd:sensorspd";
    int secs = argc > off + 1 ? 0 : 60;
    if (argc > off + 1) {
        for (const char *p = argv[off + 1]; *p >= '0' && *p <= '9'; p++)
            secs = secs * 10 + (*p - '0');
        if (secs <= 0) secs = 60;
    }
    fprintf(stderr, "Calling remote_handle_open uri='%s' len=%d secs=%d hex:", uri, (int)strlen(uri), secs);
    for (const unsigned char *p = (const unsigned char *)uri; *p; p++) fprintf(stderr, " %02x", *p);
    fprintf(stderr, "\n");
    fflush(stderr);
    uint32_t h = 0;
    int rc = remote_handle_open(uri, &h);
    fprintf(stderr, "remote_handle_open(\"%s\") rc=0x%x (%d) handle=0x%x\n", uri, rc, rc, h);
    fflush(stderr);
    if (rc == 0) {
        for (int i = 0; i < secs * 10; i++) usleep(100000);
        int crc = remote_handle_close(h);
        fprintf(stderr, "remote_handle_close rc=0x%x\n", crc);
    }
    return rc == 0 ? 0 : 1;
}
