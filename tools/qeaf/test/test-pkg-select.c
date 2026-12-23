/* Unit tests for pkg_select.c - variant selection for VQEAF v1.0 packages.
 *
 * Pure functions only: each case feeds a manifest string and a capability set
 * and checks the chosen variant (or the spec error code). Build and run through
 * tools/qeaf/test-host.sh:
 *
 *     gcc -Iinclude -Isrc -o test-pkg-select \
 *         test/test-pkg-select.c src/pkg_select.c
 */
#include <stdio.h>
#include <string.h>

#include "pkg_select.h"

static int checks;
static int failures;

#define CHECK(cond)                                                      \
    do {                                                                 \
        checks++;                                                        \
        if (!(cond)) {                                                   \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
            failures++;                                                  \
        }                                                                \
    } while (0)

#define CHECK_STR(got, want)                                             \
    do {                                                                 \
        checks++;                                                        \
        if (strcmp((got), (want)) != 0) {                                \
            printf("FAIL %s:%d: got %s, want %s\n", __FILE__, __LINE__,  \
                   (got), (want));                                       \
            failures++;                                                  \
        }                                                                \
    } while (0)

static qeaf_runtime_caps_t caps_arm64(void)
{
    qeaf_runtime_caps_t caps;
    memset(&caps, 0, sizeof caps);
    caps.arch = "aarch64";
    caps.endian = "le";
    caps.pointer_bits = 64;
    caps.simd[caps.simd_count++] = "neon";
    caps.max_texture_dim = 4096;
    caps.ram_kb = 196608;      /* 192 MiB */
    caps.filesystem = 1;
    caps.network = 1;
    caps.runtime_version = QEAF_RUNTIME_VERSION;
    return caps;
}

static qeaf_runtime_caps_t caps_x86(void)
{
    qeaf_runtime_caps_t caps = caps_arm64();
    caps.arch = "x86_64";
    caps.simd_count = 0;
    caps.simd[caps.simd_count++] = "sse2";
    return caps;
}

/* The manifest shape the SDK writes for a multi-variant app. */
static const char *MULTI_VARIANT =
"{\"spec\":\"vqeaf/1.0\",\"kind\":\"app\",\"id\":\"org.vqeaf.multi\","
"\"name\":\"Multi\",\"version\":\"1.0.0\",\"min_runtime\":\"0.3.0\","
"\"target\":{\"cpu\":{\"arch\":\"aarch64\",\"endian\":\"le\",\"pointer_bits\":64,"
"\"simd\":[\"neon\"]},\"gpu\":{\"backends\":[\"vulkan\"],"
"\"pixel_formats\":[\"rgb565\"]},\"memory\":{\"min_ram_kb\":65536},"
"\"io\":{\"filesystem\":true,\"network\":false}},"
"\"entry\":\"native/arm64/app.qen\","
"\"variants\":["
"{\"id\":\"native-gpu\",\"kind\":\"native\",\"arch\":\"aarch64\",\"gpu\":[\"vulkan\"],"
"\"simd\":[\"neon\"],\"priority\":100,\"path\":\"native/arm64/app_gpu.qen\"},"
"{\"id\":\"native-generic\",\"kind\":\"native\",\"arch\":\"aarch64\",\"priority\":50,"
"\"path\":\"native/arm64/app.qen\"},"
"{\"id\":\"bytecode\",\"kind\":\"vqe\",\"priority\":10,\"path\":\"module/app.vqe\"}]}";

static int select_from(const char *manifest, const qeaf_runtime_caps_t *caps,
                       const char *entry, qeaf_selection_t *out)
{
    return qeaf_select_variant(manifest, strlen(manifest), entry, caps, out);
}

int main(void)
{
    qeaf_selection_t out;

    /* 1. GPU present: the highest-priority variant wins, rendered on the GPU. */
    {
        qeaf_runtime_caps_t caps = caps_arm64();
        caps.gpu[caps.gpu_count++] = "vulkan";
        CHECK(select_from(MULTI_VARIANT, &caps, "native/arm64/app.qen", &out) == 0);
        CHECK_STR(out.path, "native/arm64/app_gpu.qen");
        CHECK_STR(out.variant_id, "native-gpu");
        CHECK_STR(out.render, "gpu");
        CHECK_STR(out.kind, "native");
        CHECK(out.priority == 100);
        CHECK(out.error == NULL);
    }

    /* 2. No GPU backend: software rendering picks the generic module. */
    {
        qeaf_runtime_caps_t caps = caps_arm64();
        CHECK(select_from(MULTI_VARIANT, &caps, "native/arm64/app.qen", &out) == 0);
        CHECK_STR(out.path, "native/arm64/app.qen");
        CHECK_STR(out.variant_id, "native-generic");
        CHECK_STR(out.render, "cpu");
    }

    /* 3. arm64 and aarch64 name the same CPU. */
    {
        qeaf_runtime_caps_t caps = caps_arm64();
        caps.arch = "arm64";
        CHECK(select_from(MULTI_VARIANT, &caps, NULL, &out) == 0);
        CHECK_STR(out.variant_id, "native-generic");
    }

    /* 4. Wrong CPU: SAI_ARCH before any variant is considered. */
    {
        qeaf_runtime_caps_t caps = caps_x86();
        CHECK(select_from(MULTI_VARIANT, &caps, NULL, &out) == -1);
        CHECK_STR(out.error, "SAI_ARCH");
        CHECK(strstr(out.message, "aarch64") != NULL);
    }

    /* 5. Missing SIMD: SAI_ARCH. */
    {
        qeaf_runtime_caps_t caps = caps_arm64();
        caps.simd_count = 0;
        CHECK(select_from(MULTI_VARIANT, &caps, NULL, &out) == -1);
        CHECK_STR(out.error, "SAI_ARCH");
        CHECK(strstr(out.message, "neon") != NULL);
    }

    /* 6. Pointer width mismatch: SAI_ARCH. */
    {
        qeaf_runtime_caps_t caps = caps_arm64();
        caps.pointer_bits = 32;
        CHECK(select_from(MULTI_VARIANT, &caps, NULL, &out) == -1);
        CHECK_STR(out.error, "SAI_ARCH");
    }

    /* 7. Not enough RAM: THIEU_RAM. */
    {
        qeaf_runtime_caps_t caps = caps_arm64();
        caps.ram_kb = 32768;
        CHECK(select_from(MULTI_VARIANT, &caps, NULL, &out) == -1);
        CHECK_STR(out.error, "THIEU_RAM");
    }

    /* 8. Not enough VRAM: THIEU_RAM. */
    {
        qeaf_runtime_caps_t caps = caps_arm64();
        caps.gpu[caps.gpu_count++] = "vulkan";
        const char *manifest =
            "{\"spec\":\"vqeaf/1.0\",\"kind\":\"app\",\"min_runtime\":\"0.3.0\","
            "\"target\":{\"cpu\":{\"arch\":\"aarch64\"},"
            "\"gpu\":{\"backends\":[\"vulkan\"],\"min_vram_kb\":262144},"
            "\"memory\":{\"min_ram_kb\":1024}},"
            "\"entry\":\"native/arm64/app.qen\"}";
        CHECK(select_from(manifest, &caps, "native/arm64/app.qen", &out) == -1);
        CHECK_STR(out.error, "THIEU_RAM");
    }

    /* 9. Package wants a newer runtime: SAI_RUNTIME. */
    {
        qeaf_runtime_caps_t caps = caps_arm64();
        const char *manifest =
            "{\"spec\":\"vqeaf/1.0\",\"kind\":\"app\",\"min_runtime\":\"9.9.9\","
            "\"entry\":\"native/arm64/app.qen\"}";
        CHECK(select_from(manifest, &caps, "native/arm64/app.qen", &out) == -1);
        CHECK_STR(out.error, "SAI_RUNTIME");
    }

    /* 10. Runtime equal or older than min_runtime is fine. */
    {
        qeaf_runtime_caps_t caps = caps_arm64();
        caps.runtime_version = "0.3.0";
        const char *manifest =
            "{\"spec\":\"vqeaf/1.0\",\"kind\":\"app\",\"min_runtime\":\"0.3.0\","
            "\"entry\":\"native/arm64/app.qen\"}";
        CHECK(select_from(manifest, &caps, "native/arm64/app.qen", &out) == 0);
        CHECK_STR(out.path, "native/arm64/app.qen");
    }

    /* 11. Network requirement without network capability: SAI_PERM. */
    {
        qeaf_runtime_caps_t caps = caps_arm64();
        caps.network = 0;
        const char *manifest =
            "{\"spec\":\"vqeaf/1.0\",\"kind\":\"app\",\"min_runtime\":\"0.3.0\","
            "\"target\":{\"cpu\":{\"arch\":\"aarch64\"},"
            "\"io\":{\"filesystem\":true,\"network\":true}},"
            "\"entry\":\"native/arm64/app.qen\"}";
        CHECK(select_from(manifest, &caps, "native/arm64/app.qen", &out) == -1);
        CHECK_STR(out.error, "SAI_PERM");
    }

    /* 12. Only bytecode left: this runtime has no VM, so SAI_ARCH with a
     *     message that says exactly that. */
    {
        qeaf_runtime_caps_t caps = caps_arm64();
        const char *manifest =
            "{\"spec\":\"vqeaf/1.0\",\"kind\":\"app\",\"min_runtime\":\"0.3.0\","
            "\"target\":{\"cpu\":{\"arch\":\"aarch64\"}},"
            "\"variants\":[{\"id\":\"bytecode\",\"kind\":\"vqe\",\"priority\":10,"
            "\"path\":\"module/app.vqe\"}]}";
        CHECK(select_from(manifest, &caps, NULL, &out) == -1);
        CHECK_STR(out.error, "SAI_ARCH");
        CHECK(strstr(out.message, "bytecode") != NULL);
    }

    /* 13. GPU-only package on a machine without the backend: SAI_GPU_FORMAT. */
    {
        qeaf_runtime_caps_t caps = caps_arm64();
        const char *manifest =
            "{\"spec\":\"vqeaf/1.0\",\"kind\":\"app\",\"min_runtime\":\"0.3.0\","
            "\"render\":[\"gpu\"],"
            "\"target\":{\"cpu\":{\"arch\":\"aarch64\"},"
            "\"gpu\":{\"backends\":[\"vulkan\"]}},"
            "\"variants\":[{\"id\":\"native-gpu\",\"kind\":\"native\","
            "\"arch\":\"aarch64\",\"gpu\":[\"vulkan\"],\"priority\":100,"
            "\"path\":\"native/arm64/app_gpu.qen\"}]}";
        CHECK(select_from(manifest, &caps, NULL, &out) == -1);
        CHECK_STR(out.error, "SAI_GPU_FORMAT");
        CHECK(strstr(out.message, "vulkan") != NULL);
    }

    /* 14. A manifest without variants still runs its declared entry. */
    {
        qeaf_runtime_caps_t caps = caps_arm64();
        const char *manifest =
            "{\"spec\":\"vqeaf/1.0\",\"kind\":\"app\",\"min_runtime\":\"0.3.0\","
            "\"target\":{\"cpu\":{\"arch\":\"aarch64\"}},"
            "\"entry\":\"native/arm64/app.qen\"}";
        CHECK(select_from(manifest, &caps, "native/arm64/app.qen", &out) == 0);
        CHECK_STR(out.path, "native/arm64/app.qen");
        CHECK_STR(out.variant_id, "entry");
    }

    /* 15. Neither variants nor entry: E_ENTRY. */
    {
        qeaf_runtime_caps_t caps = caps_arm64();
        const char *manifest = "{\"spec\":\"vqeaf/1.0\",\"kind\":\"app\"}";
        CHECK(select_from(manifest, &caps, NULL, &out) == -1);
        CHECK_STR(out.error, "E_ENTRY");
    }

    /* 16. Broken JSON is a manifest error, never a crash. */
    {
        qeaf_runtime_caps_t caps = caps_arm64();
        CHECK(select_from("{\"spec\":", &caps, NULL, &out) == -1);
        CHECK_STR(out.error, "E_MANIFEST");
    }

    /* 17. Widths in variants are honoured on x86_64 builds too. */
    {
        qeaf_runtime_caps_t caps = caps_x86();
        const char *manifest =
            "{\"spec\":\"vqeaf/1.0\",\"kind\":\"app\",\"min_runtime\":\"0.3.0\","
            "\"target\":{\"cpu\":{\"arch\":\"x86_64\",\"simd\":[\"sse2\"]}},"
            "\"variants\":[{\"id\":\"x64\",\"kind\":\"native\",\"arch\":\"x86_64\","
            "\"pointer_bits\":64,\"priority\":20,\"path\":\"native/x86_64/app.qen\"}]}";
        CHECK(select_from(manifest, &caps, NULL, &out) == 0);
        CHECK_STR(out.variant_id, "x64");
    }

    if (failures != 0) {
        printf("PKG_SELECT_TEST_FAIL %d/%d\n", failures, checks);
        return 1;
    }
    printf("PKG_SELECT_TEST_PASS %d\n", checks);
    return 0;
}
