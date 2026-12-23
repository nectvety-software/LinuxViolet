/* QEAF .qen loader. The header layout is frozen by compiler/qen.py:
 *   magic "QEAF-QEN1", version 1, abi, arch, flags, header 64,
 *   section_count, module_size, code/rodata/data/bss/entry/imports/exports
 *   sizes, FNV-1a payload hash, min_api, reserved.
 * Supports native ABI v2-v11 (each version has its own frozen API table import).
 * The loader refuses anything it cannot map exactly: wrong magic/abi/arch,
 * bad sizes, table overflow, hash mismatch, or a missing capability import. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "pkg_container.h"
#include "qen_loader.h"

#define QEN_HEADER_SIZE 64u
#define QEN_MAGIC "QEAF-QEN1"
/* No module-size ceiling: the QEN1 header stores module_size as uint32, so a
 * package/module can be as large as the 32-bit field and available memory
 * allow. The old 8 MiB budget rejected legitimate large .qeapp modules; the
 * loader only checks format consistency, hash and address-space overflow. */

/* Only execute modules for the machine we are running on. */
#if defined(__aarch64__)
#define QEN_ARCH 1u
#elif defined(__x86_64__)
#define QEN_ARCH 2u
#else
#define QEN_ARCH 0u
#endif

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint32_t fnv1a32(const uint8_t *data, size_t len)
{
    uint32_t v = 0x811C9DC5u;
    for (size_t i = 0; i < len; i++) {
        v ^= data[i];
        v *= 0x01000193u;
    }
    return v;
}

static void set_err(char *err, size_t errlen, const char *msg)
{
    if (err != NULL && errlen > 0) snprintf(err, errlen, "%s", msg);
}

static const char *import_for_abi(uint32_t abi)
{
    switch (abi) {
    case 2: return "qeaf_app_api_v2";
    case 3: return "qeaf_app_api_v3";
    case 4: return "qeaf_app_api_v4";
    case 5: return "qeaf_app_api_v5";
    case 6: return "qeaf_app_api_v6";
    case 7: return "qeaf_app_api_v7";
    case 8: return "qeaf_app_api_v8";
    case 9: return "qeaf_app_api_v9";
    case 10: return "qeaf_app_api_v10";
    case 11: return "qeaf_app_api_v11";
    case 12: return "qeaf_app_api_v12";
    default: return NULL;
    }
}

/* Validates and maps one .qen image. The buffer stays owned by the caller, so
 * the same code serves a bare module file and a module carried inside a
 * VQEAF v1.0 container payload. */
static int qen_load_blob(const uint8_t *blob, size_t fsize, qen_module_t *mod,
                         char *err, size_t errlen)
{
    memset(mod, 0, sizeof(*mod));
    if (fsize < (size_t)QEN_HEADER_SIZE || (uint64_t)fsize > (uint64_t)UINT32_MAX) {
        set_err(err, errlen, "module size out of range");
        return -1;
    }

    if (memcmp(blob, QEN_MAGIC, 9) != 0) { set_err(err, errlen, "bad module magic"); goto bad; }
    uint32_t module_version = blob[9];
    uint32_t abi = blob[10];
    uint32_t arch = blob[11];
    uint32_t flags = blob[12];
    uint32_t header_size = rd16(blob + 13);
    uint32_t section_count = rd16(blob + 15);
    uint32_t module_size = rd32(blob + 17);
    uint32_t code_size = rd32(blob + 21);
    uint32_t rodata_size = rd32(blob + 25);
    uint32_t data_size = rd32(blob + 29);
    uint32_t bss_size = rd32(blob + 33);
    uint32_t entry_offset = rd32(blob + 37);
    uint32_t imports_size = rd32(blob + 41);
    uint32_t exports_size = rd32(blob + 45);
    uint32_t payload_hash = rd32(blob + 49);
    uint32_t min_api = rd16(blob + 53);

    if (module_version != 1) { set_err(err, errlen, "module_version must be 1"); goto bad; }
    const char *want_import = import_for_abi(abi);
    if (want_import == NULL) { set_err(err, errlen, "unsupported abi_version"); goto bad; }
    if (arch != QEN_ARCH) { set_err(err, errlen, "module architecture mismatch"); goto bad; }
    if (flags != 0) { set_err(err, errlen, "flags must be zero"); goto bad; }
    if (header_size != QEN_HEADER_SIZE) { set_err(err, errlen, "bad header_size"); goto bad; }
    if (section_count > 16) { set_err(err, errlen, "too many sections"); goto bad; }
    if (module_size != (uint32_t)fsize) { set_err(err, errlen, "module_size mismatch"); goto bad; }
    if (min_api != abi) { set_err(err, errlen, "min_api must equal abi_version"); goto bad; }
    if ((uint64_t)code_size + rodata_size + data_size + imports_size + exports_size >
        (uint64_t)module_size - QEN_HEADER_SIZE) {
        set_err(err, errlen, "section sizes exceed payload");
        goto bad;
    }
    if (payload_hash != fnv1a32(blob + QEN_HEADER_SIZE, module_size - QEN_HEADER_SIZE)) {
        set_err(err, errlen, "payload hash mismatch");
        goto bad;
    }
    if (code_size > 0 && entry_offset >= code_size) {
        set_err(err, errlen, "entry_offset outside code");
        goto bad;
    }
    const uint8_t *payload = blob + QEN_HEADER_SIZE;
    uint32_t imports_off = code_size + rodata_size + data_size;
    uint32_t exports_off = imports_off + imports_size;

    /* capability import: exactly the table this runtime implements */
    int seen_import = 0;
    for (uint32_t i = 0; i < imports_size;) {
        const uint8_t *nul = memchr(payload + imports_off + i, 0, imports_size - i);
        if (nul == NULL) { set_err(err, errlen, "imports table not terminated"); goto bad; }
        const char *name = (const char *)(payload + imports_off + i);
        size_t n = (size_t)(nul - (const uint8_t *)name);
        if (n == 0) { set_err(err, errlen, "empty import name"); goto bad; }
        if (strcmp(name, want_import) == 0) seen_import = 1;
        for (uint32_t other = 2; other <= 12; other++) {
            const char *oname = import_for_abi(other);
            if (other != abi && oname != NULL && n == strlen(oname) &&
                memcmp(name, oname, n) == 0) {
                set_err(err, errlen, "module imports a different API table");
                goto bad;
            }
        }
        i += (uint32_t)n + 1;
    }
    if (!seen_import) { set_err(err, errlen, "missing capability import"); goto bad; }

    mod->export_count = 0;
    for (uint32_t i = 0; i < exports_size;) {
        const uint8_t *nul = memchr(payload + exports_off + i, 0, exports_size - i);
        if (nul == NULL) { set_err(err, errlen, "exports table truncated"); goto bad; }
        const char *name = (const char *)(payload + exports_off + i);
        size_t n = (size_t)(nul - (const uint8_t *)name);
        size_t rec = n + 1 + 4;
        if (n == 0 || i + rec > exports_size) { set_err(err, errlen, "bad export record"); goto bad; }
        uint32_t off = rd32(nul + 1);
        if (code_size > 0 && off >= code_size) { set_err(err, errlen, "export offset outside code"); goto bad; }
        if (mod->export_count >= QEN_MAX_EXPORTS) { set_err(err, errlen, "too many exports"); goto bad; }
        if (n >= QEN_NAME_MAX) n = QEN_NAME_MAX - 1;
        memcpy(mod->export_names[mod->export_count], name, n);
        mod->export_names[mod->export_count][n] = 0;
        mod->export_offsets[mod->export_count] = off;
        mod->export_count++;
        i += (uint32_t)rec;
    }

    uint64_t total64 = (uint64_t)code_size + rodata_size + data_size + bss_size;
    if (total64 == 0) { set_err(err, errlen, "module has no loadable sections"); goto bad; }
    long pagesize = sysconf(_SC_PAGESIZE);
    if (pagesize <= 0) pagesize = 4096;
    if (total64 > (uint64_t)SIZE_MAX - ((size_t)pagesize - 1u)) {
        set_err(err, errlen, "module sections too large");
        goto bad;
    }
    size_t total = (size_t)total64;
    size_t map_len = (total + (size_t)pagesize - 1u) & ~((size_t)pagesize - 1u);
    /* .qen modules that contain data pointer tables are linked against this
     * fixed base; PIC-only modules work at any address but map here too. */
    void *want = (void *)(uintptr_t)0x40000000u;
    uint8_t *map = mmap(want, map_len, PROT_READ | PROT_WRITE | PROT_EXEC,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (map == MAP_FAILED || map != want) {
        if (map != MAP_FAILED)
            munmap(map, map_len);
        set_err(err, errlen, "cannot map module at 0x40000000");
        goto bad;
    }
    memcpy(map, payload, code_size);
    memcpy(map + code_size, payload + code_size, rodata_size);
    memcpy(map + code_size + rodata_size, payload + code_size + rodata_size, data_size);
    __builtin___clear_cache((char *)map, (char *)map + code_size);
    /* drop write permission on the whole code pages; a code section smaller
     * than one page stays RWX because it shares its page with rodata/data */
    size_t code_pages = ((size_t)code_size / (size_t)pagesize) * (size_t)pagesize;
    if (code_pages > 0 && mprotect(map, code_pages, PROT_READ | PROT_EXEC) != 0) {
        munmap(map, map_len);
        set_err(err, errlen, "mprotect failed");
        goto bad;
    }

    mod->map = map;
    mod->map_len = map_len;
    mod->code_size = code_size;
    mod->rodata_size = rodata_size;
    mod->data_size = data_size;
    mod->bss_size = bss_size;
    mod->abi_version = abi;
    mod->entry_offset = entry_offset;
    return 0;

bad:
    return -1;
}

static int has_suffix(const char *text, const char *suffix)
{
    size_t text_len = strlen(text), suffix_len = strlen(suffix);
    return text_len >= suffix_len &&
           strcmp(text + text_len - suffix_len, suffix) == 0;
}

/* Loads a module from a file: a bare .qen, or a VQEAF v1.0 container whose
 * manifest `entry` names the module inside the payload. A file that carries no
 * VQFA magic keeps the original path, so every existing package loads exactly
 * as before. */
int qen_load(const char *path, qen_module_t *mod, char *err, size_t errlen)
{
    pkg_container_t pkg;
    int state = pkg_container_open(path, &pkg, err, errlen);
    if (state == 0) {
        char entry_name[PKG_CONTAINER_PATH_MAX];
        int rc = -1;
        const pkg_entry_t *entry;
        unsigned char *data = NULL;
        size_t len = 0;
        if (pkg_container_manifest_string(&pkg, "entry", entry_name,
                                          sizeof entry_name) != 0) {
            set_err(err, errlen, "container manifest has no entry");
        } else if (!has_suffix(entry_name, ".qen")) {
            snprintf(err, errlen, "container entry %s is not a native module",
                     entry_name);
        } else if ((entry = pkg_container_find(&pkg, entry_name)) == NULL) {
            snprintf(err, errlen, "container entry %s is missing from the payload",
                     entry_name);
        } else if (pkg_container_read_entry(&pkg, entry, &data, &len,
                                            err, errlen) == 0) {
            rc = qen_load_blob(data, len, mod, err, errlen);
            free(data);
        }
        pkg_container_close(&pkg);
        return rc;
    }
    if (state < 0) return -1;      /* a v1.0 container that failed verification */

    memset(mod, 0, sizeof(*mod));
    FILE *f = fopen(path, "rb");
    if (f == NULL) { set_err(err, errlen, "cannot open module"); return -1; }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); set_err(err, errlen, "seek failed"); return -1; }
    long fsize = ftell(f);
    if (fsize < (long)QEN_HEADER_SIZE || (uint64_t)fsize > (uint64_t)UINT32_MAX) {
        fclose(f);
        set_err(err, errlen, "module size out of range");
        return -1;
    }
    rewind(f);
    uint8_t *blob = malloc((size_t)fsize);
    if (blob == NULL) { fclose(f); set_err(err, errlen, "out of memory"); return -1; }
    if (fread(blob, 1, (size_t)fsize, f) != (size_t)fsize) {
        free(blob);
        fclose(f);
        set_err(err, errlen, "short read");
        return -1;
    }
    fclose(f);
    int rc = qen_load_blob(blob, (size_t)fsize, mod, err, errlen);
    free(blob);
    return rc;
}

void qen_unload(qen_module_t *mod)
{
    if (mod->map != NULL && mod->map_len > 0)
        munmap(mod->map, mod->map_len);
    memset(mod, 0, sizeof(*mod));
}

void *qen_export(const qen_module_t *mod, const char *name)
{
    for (int i = 0; i < mod->export_count; i++) {
        if (strcmp(mod->export_names[i], name) == 0)
            return mod->map + mod->export_offsets[i];
    }
    return NULL;
}
