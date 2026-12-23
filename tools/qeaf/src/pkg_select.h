/* pkg_select.h - VQEAF v1.0 variant selection (spec section 7.2/7.3).
 *
 * A package can ship several payloads for the same app: a native module built
 * for a specific CPU/GPU profile, a generic module, and `.vqe` bytecode. This
 * module answers one question - which of them should this machine run - and
 * returns the spec's error code when none applies:
 *
 *   SAI_ARCH         arch/pointer_bits/endian do not match
 *   SAI_GPU_FORMAT   no usable GPU backend or pixel format
 *   THIEU_RAM        RAM/VRAM below the package minimum
 *   SAI_RUNTIME      min_runtime is newer than this runtime
 *   SAI_PERM         the package needs I/O this build cannot grant
 *
 * The function is pure: manifest bytes in, choice out, no I/O. qeaf_caps_detect()
 * fills the machine description (arch, SIMD, GPU backends, RAM) - and honours
 * the QEAF_TEST_* overrides so a host test can simulate a weak device without
 * changing the build.
 */
#ifndef PKG_SELECT_H
#define PKG_SELECT_H

#include <stddef.h>
#include <stdint.h>

#include "pkg_container.h"

/* What the runtime reports to version checks; bump with the SDK. */
#define QEAF_RUNTIME_VERSION "0.3.0"

#define QEAF_MAX_SIMD 4
#define QEAF_MAX_GPU 4

typedef struct {
    const char *arch;               /* "aarch64" | "x86_64" */
    const char *endian;             /* "le" */
    int pointer_bits;
    const char *simd[QEAF_MAX_SIMD];
    int simd_count;
    const char *gpu[QEAF_MAX_GPU];  /* usable backends, best first */
    int gpu_count;
    int max_texture_dim;
    int vram_kb;
    int ram_kb;
    int filesystem;
    int network;
    const char *runtime_version;
} qeaf_runtime_caps_t;

typedef struct {
    int selected;
    char path[PKG_CONTAINER_PATH_MAX];
    char kind[12];                  /* native | vqe */
    char render[8];                 /* gpu | cpu */
    char variant_id[48];
    int priority;
    const char *error;              /* NULL when selected */
    char message[220];
} qeaf_selection_t;

/* Fill `caps` from the running machine (and QEAF_TEST_* overrides). */
void qeaf_caps_detect(qeaf_runtime_caps_t *caps);

/* 0 when a variant was chosen, -1 with out->error set otherwise. `fallback`
 * is the manifest `entry` path, used when the manifest carries no variants. */
int qeaf_select_variant(const char *manifest, size_t manifest_len,
                        const char *fallback_entry,
                        const qeaf_runtime_caps_t *caps,
                        qeaf_selection_t *out);

#endif /* PKG_SELECT_H */
