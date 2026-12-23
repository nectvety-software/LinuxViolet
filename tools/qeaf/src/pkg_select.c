/* pkg_select.c - see pkg_select.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "qeaf_json.h"
#include "pkg_select.h"

#define SELECT_JSON_VALUES 4096

typedef struct {
    qeaf_json_doc doc;
    qeaf_json_value *nodes;
    const char *text;
} json_view;

static int view_open(json_view *view, const char *text, size_t len)
{
    view->nodes = calloc(SELECT_JSON_VALUES, sizeof *view->nodes);
    if (view->nodes == NULL) return -1;
    view->text = text;
    view->doc.nodes = view->nodes;
    view->doc.capacity = SELECT_JSON_VALUES;
    view->doc.count = 0;
    qeaf_json_error err;
    if (qeaf_json_parse(&view->doc, text, len, &err) != 0) {
        free(view->nodes);
        view->nodes = NULL;
        return -1;
    }
    return 0;
}

static void view_close(json_view *view)
{
    free(view->nodes);
    view->nodes = NULL;
}

static int object_get(const json_view *view, int object, const char *key)
{
    return qeaf_json_object_get(&view->doc, view->text, object, key);
}

static int string_at(const json_view *view, int index, char *out, size_t cap, const char *fallback)
{
    if (index < 0 || qeaf_json_string(&view->doc, view->text, index, out, cap) < 0) {
        snprintf(out, cap, "%s", fallback);
        return 0;
    }
    return 1;
}

static int u64_at(const json_view *view, int index, unsigned long long fallback)
{
    char buffer[32];
    if (index < 0) return (int)fallback;
    if (qeaf_json_number_text(&view->doc, view->text, index, buffer, sizeof buffer) < 0)
        return (int)fallback;
    char *end = NULL;
    unsigned long long value = strtoull(buffer, &end, 10);
    if (end == NULL || *end != '\0') return (int)fallback;
    return (int)value;
}

static int bool_at(const json_view *view, int index, int fallback)
{
    if (index < 0) return fallback;
    if (qeaf_json_type_of(&view->doc, index) != QEAF_JSON_BOOL) return fallback;
    return qeaf_json_bool(&view->doc, index);
}

/* Reads a JSON array of strings into out[] (at most cap). */
static int string_list(const json_view *view, int index, const char *out[],
                       char storage[][24], int cap)
{
    int count = 0;
    if (index < 0 || qeaf_json_type_of(&view->doc, index) != QEAF_JSON_ARRAY) return 0;
    int slots = qeaf_json_array_size(&view->doc, index);
    for (int i = 0; i < slots && count < cap; i++) {
        int item = qeaf_json_array_at(&view->doc, index, i);
        if (item >= 0 && qeaf_json_string(&view->doc, view->text, item,
                                          storage[count], 24) >= 0) {
            out[count] = storage[count];
            count++;
        }
    }
    return count;
}

/* ------------------------------------------------------------- semver ---- */

static int parse_semver(const char *text, int out[3])
{
    out[0] = out[1] = out[2] = 0;
    if (text == NULL) return -1;
    int part = 0;
    const char *p = text;
    while (*p != '\0' && part < 3) {
        if (*p < '0' || *p > '9') return -1;
        int value = 0;
        while (*p >= '0' && *p <= '9') {
            value = value * 10 + (*p - '0');
            if (value > 1000000) return -1;
            p++;
        }
        out[part++] = value;
        if (*p == '.') { p++; continue; }
        break;
    }
    return part > 0 ? 0 : -1;
}

static int semver_newer(const char *left, const char *right)
{
    int a[3], b[3];
    if (parse_semver(left, a) != 0 || parse_semver(right, b) != 0) return 0;
    for (int i = 0; i < 3; i++) {
        if (a[i] != b[i]) return a[i] > b[i];
    }
    return 0;
}

/* ------------------------------------------------------------ selection -- */

static int list_contains(const char *const *list, int count, const char *value)
{
    for (int i = 0; i < count; i++)
        if (list[i] != NULL && strcmp(list[i], value) == 0) return 1;
    return 0;
}

static int caps_has_simd(const qeaf_runtime_caps_t *caps, const char *name)
{
    return list_contains(caps->simd, caps->simd_count, name);
}

static int caps_has_gpu(const qeaf_runtime_caps_t *caps, const char *name)
{
    return list_contains(caps->gpu, caps->gpu_count, name);
}

/* A variant is compatible when its arch/simd match the machine and, unless
 * `ignore_gpu`, one of its GPU backends is available. */
static int variant_compatible(const json_view *view, int item,
                              const qeaf_runtime_caps_t *caps, int ignore_gpu,
                              char *render, size_t render_cap)
{
    char arch[24];
    int arch_index = object_get(view, item, "arch");
    snprintf(render, render_cap, "cpu");
    if (arch_index >= 0) {
        string_at(view, arch_index, arch, sizeof arch, "");
        /* "arm64" and "aarch64" are the same CPU; the SDK writes both. */
        int same = strcmp(arch, caps->arch) == 0 ||
                   (strcmp(arch, "arm64") == 0 && strcmp(caps->arch, "aarch64") == 0) ||
                   (strcmp(arch, "aarch64") == 0 && strcmp(caps->arch, "arm64") == 0);
        if (!same) return 0;
    }
    int endian_index = object_get(view, item, "endian");
    if (endian_index >= 0) {
        char endian[8];
        string_at(view, endian_index, endian, sizeof endian, "le");
        if (strcmp(endian, caps->endian) != 0) return 0;
    }
    int bits_index = object_get(view, item, "pointer_bits");
    if (bits_index >= 0 && u64_at(view, bits_index, 64) != caps->pointer_bits) return 0;

    const char *simd[QEAF_MAX_SIMD];
    char simd_storage[QEAF_MAX_SIMD][24];
    int simd_count = string_list(view, object_get(view, item, "simd"), simd, simd_storage,
                                 QEAF_MAX_SIMD);
    for (int i = 0; i < simd_count; i++)
        if (!caps_has_simd(caps, simd[i])) return 0;

    const char *gpu[QEAF_MAX_GPU];
    char gpu_storage[QEAF_MAX_GPU][24];
    int gpu_count = string_list(view, object_get(view, item, "gpu"), gpu, gpu_storage,
                                QEAF_MAX_GPU);
    for (int i = 0; i < gpu_count; i++) {
        if (strcmp(gpu[i], "none") == 0) continue;
        if (caps_has_gpu(caps, gpu[i])) {
            snprintf(render, render_cap, "gpu");
            return 1;
        }
    }
    if (ignore_gpu) return 1;      /* software fallback keeps the module */
    return gpu_count == 0;         /* a GPU-only variant needs the backend */
}

/* Highest-priority compatible native variant wins (spec 7.3 step 2). */
static int select_best(const json_view *view, int variants_index,
                       const qeaf_runtime_caps_t *caps, int ignore_gpu,
                       qeaf_selection_t *out)
{
    int best_priority = -1;
    int slots = qeaf_json_array_size(&view->doc, variants_index);
    for (int i = 0; i < slots; i++) {
        int item = qeaf_json_array_at(&view->doc, variants_index, i);
        if (item < 0 || qeaf_json_type_of(&view->doc, item) != QEAF_JSON_OBJECT) continue;
        char kind[12];
        string_at(view, object_get(view, item, "kind"), kind, sizeof kind, "");
        if (strcmp(kind, "native") != 0) continue;
        char render[8];
        if (!variant_compatible(view, item, caps, ignore_gpu, render, sizeof render)) continue;
        int priority = u64_at(view, object_get(view, item, "priority"), 0);
        if (priority <= best_priority) continue;
        char path[PKG_CONTAINER_PATH_MAX];
        if (!string_at(view, object_get(view, item, "path"), path, sizeof path, "")) continue;
        best_priority = priority;
        out->selected = 1;
        out->priority = priority;
        snprintf(out->path, sizeof out->path, "%s", path);
        snprintf(out->kind, sizeof out->kind, "%s", kind);
        snprintf(out->render, sizeof out->render, "%s", render);
        string_at(view, object_get(view, item, "id"), out->variant_id,
                  sizeof out->variant_id, kind);
    }
    return out->selected ? 0 : -1;
}

static void fail(qeaf_selection_t *out, const char *code, const char *message)
{
    out->selected = 0;
    out->error = code;
    snprintf(out->message, sizeof out->message, "%s", message);
}

int qeaf_select_variant(const char *manifest, size_t manifest_len,
                        const char *fallback_entry,
                        const qeaf_runtime_caps_t *caps,
                        qeaf_selection_t *out)
{
    memset(out, 0, sizeof *out);
    json_view view;
    if (view_open(&view, manifest, manifest_len) != 0) {
        fail(out, "E_MANIFEST", "manifest không đọc được");
        return -1;
    }
    int root = qeaf_json_root(&view.doc);
    if (root < 0) { view_close(&view); fail(out, "E_MANIFEST", "manifest rỗng"); return -1; }

    /* spec 7.1: reject before anything else when the runtime is too old */
    char min_runtime[24] = "";
    string_at(&view, object_get(&view, root, "min_runtime"), min_runtime,
              sizeof min_runtime, "0.0.0");
    if (semver_newer(min_runtime, caps->runtime_version)) {
        char message[160];
        snprintf(message, sizeof message, "gói cần runtime %s, runtime này là %s",
                 min_runtime, caps->runtime_version);
        fail(out, "SAI_RUNTIME", message);
        view_close(&view);
        return -1;
    }

    int target = object_get(&view, root, "target");
    int cpu = target >= 0 ? object_get(&view, target, "cpu") : -1;
    int gpu = target >= 0 ? object_get(&view, target, "gpu") : -1;
    int memory = target >= 0 ? object_get(&view, target, "memory") : -1;
    int io = target >= 0 ? object_get(&view, target, "io") : -1;

    if (cpu >= 0) {
        char arch[24] = "";
        string_at(&view, object_get(&view, cpu, "arch"), arch, sizeof arch, "");
        int same = arch[0] == '\0' || strcmp(arch, caps->arch) == 0 ||
                   (strcmp(arch, "arm64") == 0 && strcmp(caps->arch, "aarch64") == 0) ||
                   (strcmp(arch, "aarch64") == 0 && strcmp(caps->arch, "arm64") == 0);
        if (!same) {
            char message[160];
            snprintf(message, sizeof message, "gói dành cho %s, máy này là %s",
                     arch, caps->arch);
            fail(out, "SAI_ARCH", message);
            view_close(&view);
            return -1;
        }
        char endian[8];
        string_at(&view, object_get(&view, cpu, "endian"), endian, sizeof endian, "le");
        if (strcmp(endian, caps->endian) != 0) {
            fail(out, "SAI_ARCH", "gói yêu cầu endianness khác");
            view_close(&view);
            return -1;
        }
        int bits = u64_at(&view, object_get(&view, cpu, "pointer_bits"), caps->pointer_bits);
        if (bits != caps->pointer_bits) {
            fail(out, "SAI_ARCH", "gói yêu cầu con trỏ khác độ rộng của máy");
            view_close(&view);
            return -1;
        }
        const char *simd[QEAF_MAX_SIMD];
        char simd_storage[QEAF_MAX_SIMD][24];
        int simd_count = string_list(&view, object_get(&view, cpu, "simd"), simd,
                                     simd_storage, QEAF_MAX_SIMD);
        for (int i = 0; i < simd_count; i++) {
            if (!caps_has_simd(caps, simd[i])) {
                char message[160];
                snprintf(message, sizeof message, "gói cần SIMD %s, máy này không có",
                         simd[i]);
                fail(out, "SAI_ARCH", message);
                view_close(&view);
                return -1;
            }
        }
    }
    if (memory >= 0) {
        int need = u64_at(&view, object_get(&view, memory, "min_ram_kb"), 0);
        if (need > 0 && need > caps->ram_kb) {
            char message[160];
            snprintf(message, sizeof message, "cần %d KB RAM, máy còn %d KB",
                     need, caps->ram_kb);
            fail(out, "THIEU_RAM", message);
            view_close(&view);
            return -1;
        }
    }
    if (gpu >= 0) {
        int need_vram = u64_at(&view, object_get(&view, gpu, "min_vram_kb"), 0);
        if (need_vram > 0 && need_vram > caps->vram_kb) {
            char message[160];
            snprintf(message, sizeof message, "cần %d KB VRAM, máy có %d KB",
                     need_vram, caps->vram_kb);
            fail(out, "THIEU_RAM", message);
            view_close(&view);
            return -1;
        }
    }
    if (io >= 0) {
        if (bool_at(&view, object_get(&view, io, "filesystem"), 0) && !caps->filesystem) {
            fail(out, "SAI_PERM", "gói cần truy cập tệp nhưng runtime không cấp");
            view_close(&view);
            return -1;
        }
        if (bool_at(&view, object_get(&view, io, "network"), 0) && !caps->network) {
            fail(out, "SAI_PERM", "gói cần mạng nhưng runtime không cấp");
            view_close(&view);
            return -1;
        }
    }

    /* Software rendering is allowed only when the manifest says so. */
    int allow_cpu_render = 0;
    int render_index = object_get(&view, root, "render");
    if (render_index >= 0) {
        const char *render[4];
        char render_storage[4][24];
        int render_count = string_list(&view, render_index, render, render_storage, 4);
        for (int i = 0; i < render_count; i++)
            if (strcmp(render[i], "cpu") == 0) allow_cpu_render = 1;
        if (render_count == 0) allow_cpu_render = 1;
    } else {
        allow_cpu_render = 1;   /* no explicit preference: software is fine */
    }

    /* A package that insists on GPU rendering (render: ["gpu"]) cannot run on a
     * machine with no usable backend at all, whatever variants it ships. */
    if (!allow_cpu_render && gpu >= 0) {
        const char *gpu_backends[QEAF_MAX_GPU];
        char gpu_storage[QEAF_MAX_GPU][24];
        int gpu_count = string_list(&view, object_get(&view, gpu, "backends"),
                                    gpu_backends, gpu_storage, QEAF_MAX_GPU);
        int have_backend = 0;
        for (int i = 0; i < gpu_count; i++)
            if (caps_has_gpu(caps, gpu_backends[i])) have_backend = 1;
        if (gpu_count > 0 && !have_backend) {
            char message[180];
            snprintf(message, sizeof message,
                     "gói chỉ chạy trên GPU %s và máy này không có backend đó",
                     gpu_backends[0]);
            fail(out, "SAI_GPU_FORMAT", message);
            view_close(&view);
            return -1;
        }
    }

    int variants = object_get(&view, root, "variants");
    if (variants >= 0 && qeaf_json_type_of(&view.doc, variants) == QEAF_JSON_ARRAY) {
        if (select_best(&view, variants, caps, 0, out) < 0 && allow_cpu_render) {
            memset(out, 0, sizeof *out);
            select_best(&view, variants, caps, 1, out);
        }
        if (out->selected) {
            view_close(&view);
            return 0;
        }
        /* Nothing ran: was it the GPU or the CPU? */
        int slots = qeaf_json_array_size(&view.doc, variants);
        for (int i = 0; i < slots; i++) {
            int item = qeaf_json_array_at(&view.doc, variants, i);
            if (item < 0 || qeaf_json_type_of(&view.doc, item) != QEAF_JSON_OBJECT) continue;
            char kind[12];
            string_at(&view, object_get(&view, item, "kind"), kind, sizeof kind, "");
            if (strcmp(kind, "vqe") == 0) {
                fail(out, "SAI_ARCH",
                     "chỉ còn variant bytecode .vqe và runtime này không có máy ảo bytecode");
                view_close(&view);
                return -1;
            }
        }
        const char *gpu_backends[QEAF_MAX_GPU];
        char gpu_storage[QEAF_MAX_GPU][24];
        int gpu_count = gpu >= 0 ? string_list(&view, object_get(&view, gpu, "backends"),
                                               gpu_backends, gpu_storage, QEAF_MAX_GPU) : 0;
        if (gpu_count > 0) {
            char message[160];
            snprintf(message, sizeof message, "gói cần GPU %s, máy không có backend tương thích",
                     gpu_backends[0]);
            fail(out, "SAI_GPU_FORMAT", message);
        } else {
            fail(out, "SAI_ARCH", "không có variant nào hợp với CPU/GPU của máy");
        }
        view_close(&view);
        return -1;
    }

    /* A v1.0 container without `variants` still runs its declared entry. */
    if (fallback_entry != NULL && fallback_entry[0] != '\0') {
        out->selected = 1;
        out->priority = 0;
        snprintf(out->path, sizeof out->path, "%s", fallback_entry);
        snprintf(out->kind, sizeof out->kind, "native");
        snprintf(out->render, sizeof out->render, "cpu");
        snprintf(out->variant_id, sizeof out->variant_id, "entry");
        view_close(&view);
        return 0;
    }
    fail(out, "E_ENTRY", "manifest không có entry lẫn variants");
    view_close(&view);
    return -1;
}

