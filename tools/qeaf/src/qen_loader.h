/* QEAF .qen module loader: map code|rodata|data|bss contiguously and expose
 * the export table. Mirrors compiler/qen.py + qenlink.py on the device. */
#ifndef QEN_LOADER_H
#define QEN_LOADER_H

#include <stddef.h>
#include <stdint.h>

/* qenlink exports every global code symbol; a multi-file app can easily
 * pass the old 64-symbol ceiling (code editor: 94). */
#define QEN_MAX_EXPORTS 256
#define QEN_NAME_MAX 48

typedef struct {
    uint8_t *map;
    size_t map_len;
    size_t code_size, rodata_size, data_size, bss_size;
    uint32_t abi_version;
    uint32_t entry_offset;
    int export_count;
    char export_names[QEN_MAX_EXPORTS][QEN_NAME_MAX];
    uint32_t export_offsets[QEN_MAX_EXPORTS];
} qen_module_t;

/* Loads and validates a module. Returns 0 on success, -1 with err filled. */
int qen_load(const char *path, qen_module_t *mod, char *err, size_t errlen);
void qen_unload(qen_module_t *mod);

/* Returns the mapped address of an export, or NULL. */
void *qen_export(const qen_module_t *mod, const char *name);

#endif
