/* QEAF v7 app-private storage helpers.
 *
 * v7 write_file/list_dir/remove_file operate on paths relative to the app's
 * data directory. read_file stays rooted at the package directory, so reading
 * back a stored file uses the "data/" prefix. This header hides that asymmetry
 * and rejects empty/absolute/backslash/`..` paths before the host sees them.
 *
 * Header-only and freestanding.
 */
#ifndef VQEAF_QEAF_STORAGE_H
#define VQEAF_QEAF_STORAGE_H

#include "qeaf_api.h"

#define QEAF_STORAGE_DATA_PREFIX "data/"
#define QEAF_STORAGE_MAX_NAME 180u

static inline const qeaf_app_api_v7 *qeaf_storage_v7(const qeaf_app_api_v6 *api)
{
    const qeaf_app_api_v7 *v7 = qeaf_api_v7(api);
    if(v7 == 0) return 0;
    if(v7->write_file == 0 || v7->list_dir == 0 || v7->remove_file == 0)
        return 0;
    return v7;
}

static inline int qeaf_storage_available(const qeaf_app_api_v6 *api)
{
    return qeaf_storage_v7(api) != 0;
}

/* Names are relative to the data directory. Empty is allowed only for listing
 * the data root. */
static inline int qeaf_storage_name_ok(const char *name, int allow_empty)
{
    if(name == 0) return 0;
    if(name[0] == 0) return allow_empty ? 1 : 0;
    if(name[0] == '/') return 0;
    uint32_t len = 0;
    for(const char *p = name; *p != 0; p++) {
        if(*p == '\\') return 0;
        if(p[0] == '.' && p[1] == '.') return 0;
        if(++len >= QEAF_STORAGE_MAX_NAME) return 0;
    }
    return 1;
}

static inline int qeaf_storage_write(const qeaf_app_api_v6 *api,
                                     const char *name,
                                     const void *data, size_t size)
{
    if(!qeaf_storage_name_ok(name, 0)) return -1;
    const qeaf_app_api_v7 *v7 = qeaf_storage_v7(api);
    if(v7 == 0) return -1;
    return v7->write_file(name, data, size);
}

static inline int qeaf_storage_write_text(const qeaf_app_api_v6 *api,
                                          const char *name,
                                          const char *text)
{
    if(text == 0) return -1;
    size_t size = 0;
    while(text[size] != 0) size++;
    return qeaf_storage_write(api, name, text, size);
}

static inline int qeaf_storage_read_text(const qeaf_app_api_v6 *api,
                                         const char *name,
                                         char *out, uint32_t capacity,
                                         int32_t *out_size)
{
    if(out == 0 || capacity == 0 || !qeaf_storage_name_ok(name, 0)) return -1;
    if(api == 0 || api->read_file == 0 || api->free == 0) return -1;

    char path[QEAF_STORAGE_MAX_NAME + 8u];
    const char *prefix = QEAF_STORAGE_DATA_PREFIX;
    size_t n = 0;
    while(prefix[n] != 0) {
        path[n] = prefix[n];
        n++;
    }
    size_t i = 0;
    while(name[i] != 0 && n + i + 1 < sizeof(path)) {
        path[n + i] = name[i];
        i++;
    }
    if(name[i] != 0) return -1;
    path[n + i] = 0;

    void *raw = 0;
    size_t size = 0;
    if(api->read_file(path, &raw, &size) != 0 || raw == 0) return -1;
    if(size >= (size_t)capacity) {
        api->free(raw);
        return -1;
    }
    char *dst = (char *)raw;
    for(size_t j = 0; j < size; j++) out[j] = dst[j];
    out[size] = 0;
    if(out_size != 0) *out_size = (int32_t)size;
    api->free(raw);
    return 0;
}

/* buf receives newline-separated names, directories with a trailing '/'; the
 * return value is the byte count (0..capacity-1) or -1. */
static inline int qeaf_storage_list(const qeaf_app_api_v6 *api,
                                    const char *name,
                                    char *buf, uint32_t capacity)
{
    if(buf == 0 || capacity == 0 || !qeaf_storage_name_ok(name, 1)) return -1;
    const qeaf_app_api_v7 *v7 = qeaf_storage_v7(api);
    if(v7 == 0) return -1;
    return v7->list_dir(name, buf, capacity);
}

static inline int qeaf_storage_remove(const qeaf_app_api_v6 *api,
                                      const char *name)
{
    if(!qeaf_storage_name_ok(name, 0)) return -1;
    const qeaf_app_api_v7 *v7 = qeaf_storage_v7(api);
    if(v7 == 0) return -1;
    return v7->remove_file(name);
}

#endif /* VQEAF_QEAF_STORAGE_H */
