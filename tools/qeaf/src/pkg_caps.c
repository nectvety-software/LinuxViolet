/* pkg_caps.c - describe the running machine for variant selection.
 *
 * Kept apart from pkg_select.c so the selection policy stays a pure function
 * (the unit test links it without any IPC or /proc access). The QEAF_TEST_*
 * variables let a host test simulate a weaker device: RAM, VRAM, GPU backends
 * and CPU arch can all be forced without rebuilding the runtime.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pkg_select.h"
#include "qeaf_gpu_ipc.h"

static int read_meminfo_kb(void)
{
    FILE *f = fopen("/proc/meminfo", "r");
    if (f == NULL) return 0;
    char line[256];
    int available = 0, total = 0;
    while (fgets(line, sizeof line, f) != NULL) {
        unsigned long kb;
        if (sscanf(line, "MemAvailable: %lu kB", &kb) == 1) available = (int)kb;
        else if (sscanf(line, "MemTotal: %lu kB", &kb) == 1) total = (int)kb;
    }
    fclose(f);
    return available > 0 ? available : total;
}

/* The GPU is real only when the helper process answers INFO (Turnip/KGSL). */
static int probe_gpu(void)
{
    char reply[192];
    return qeaf_gpu_ipc_request("INFO", reply, sizeof reply) == 0;
}

static void parse_gpu_override(qeaf_runtime_caps_t *caps, const char *forced,
                               char storage[QEAF_MAX_GPU][24])
{
    caps->gpu_count = 0;
    const char *p = forced;
    while (*p != '\0' && caps->gpu_count < QEAF_MAX_GPU) {
        const char *comma = strchr(p, ',');
        size_t len = comma != NULL ? (size_t)(comma - p) : strlen(p);
        if (len > 0 && len < 24) {
            char *slot = storage[caps->gpu_count];
            memcpy(slot, p, len);
            slot[len] = '\0';
            /* "none" means "no GPU at all", not a backend named none */
            if (strcmp(slot, "none") != 0) {
                caps->gpu[caps->gpu_count] = slot;
                caps->gpu_count++;
            }
        }
        if (comma == NULL) break;
        p = comma + 1;
    }
}

void qeaf_caps_detect(qeaf_runtime_caps_t *caps)
{
    static char gpu_storage[QEAF_MAX_GPU][24];
    static char arch_storage[24];

    memset(caps, 0, sizeof *caps);
#if defined(__aarch64__)
    caps->arch = "aarch64";
    caps->simd[caps->simd_count++] = "neon";
#elif defined(__x86_64__)
    caps->arch = "x86_64";
    caps->simd[caps->simd_count++] = "sse2";
#else
    caps->arch = "unknown";
#endif
    caps->endian = "le";
    caps->pointer_bits = (int)(sizeof(void *) * 8);
    caps->max_texture_dim = 4096;
    caps->ram_kb = read_meminfo_kb();
    caps->filesystem = 1;
    caps->network = 1;
    caps->runtime_version = QEAF_RUNTIME_VERSION;

    const char *forced = getenv("QEAF_TEST_GPU");
    if (forced != NULL) {
        parse_gpu_override(caps, forced, gpu_storage);
    } else if (probe_gpu()) {
        caps->gpu[caps->gpu_count++] = "vulkan";
    }

    const char *ram = getenv("QEAF_TEST_RAM_KB");
    if (ram != NULL && *ram != '\0') caps->ram_kb = atoi(ram);
    const char *vram = getenv("QEAF_TEST_VRAM_KB");
    if (vram != NULL && *vram != '\0') caps->vram_kb = atoi(vram);
    const char *arch = getenv("QEAF_TEST_ARCH");
    if (arch != NULL && *arch != '\0') {
        snprintf(arch_storage, sizeof arch_storage, "%s", arch);
        caps->arch = arch_storage;
    }
}
