/* QEAPP native ABI v2-v11 - module/simulator contract.
 *
 * The framework call table lives in qeaf_api.h. This header defines the
 * permission bits, lifecycle event ids, module export/import names, the
 * optional input event and the optional v7 tick callback.
 * The .qen container layout is documented in docs/QEAPP_NATIVE_ABI_V2.md and
 * implemented in sdk/compiler/qen.py + platform/violet/ui/vqeaf_qeapp_native.c.
 */
#ifndef VQEAF_QEAF_NATIVE_ABI_H
#define VQEAF_QEAF_NATIVE_ABI_H

#include <stdint.h>
#include <string.h>

#include "qeaf_api.h"

#define VQEAF_QEAPP_ABI_VERSION 2u
#define VQEAF_QEN_MAGIC "QEAF-QEN1"

typedef enum {
    QEAF_PERM_UI_DISPLAY = 1u << 0,
    QEAF_PERM_STORAGE_READ = 1u << 1,
    QEAF_PERM_STORAGE_WRITE_APP = 1u << 2,
    QEAF_PERM_INPUT_RECEIVE = 1u << 3,
    QEAF_PERM_MEDIA_READ = 1u << 4,
    QEAF_PERM_NET_INTERNET = 1u << 5,
    QEAF_PERM_UI_OVERLAY = 1u << 6,
    QEAF_PERM_AUDIO_PLAYBACK = 1u << 7,
    QEAF_PERM_AUDIO_CAPTURE = 1u << 8,
    QEAF_PERM_GPU_USE = 1u << 9,
    QEAF_PERM_BT_USE = 1u << 10,
} qeaf_permission_t;

typedef enum {
    QEAF_APP_CREATE = 0,
    QEAF_APP_START,
    QEAF_APP_PAUSE,
    QEAF_APP_RESUME,
    QEAF_APP_STOP,
    QEAF_APP_DESTROY,
} qeaf_lifecycle_event_t;

/* Required module exports (name -> offset into the code section). pause and
 * resume are optional; on_input opts into interactive host/device sessions and
 * is called only while input.receive is granted. on_tick is optional on a v7
 * module; the runtime calls it at roughly 60 Hz while the app is running. */
#define QEAPP_EXPORT_CREATE   "create"
#define QEAPP_EXPORT_START    "start"
#define QEAPP_EXPORT_PAUSE    "pause"
#define QEAPP_EXPORT_RESUME   "resume"
#define QEAPP_EXPORT_STOP     "stop"
#define QEAPP_EXPORT_DESTROY  "destroy"
#define QEAPP_EXPORT_ON_INPUT "on_input"
#define QEAPP_EXPORT_ON_TICK  "on_tick"

/* The only framework import a v2 module may declare. The API table itself is
 * passed to create(); imports are a capability check, not address binding.
 * v3 modules import QEAPP_IMPORT_API_V3 instead and keep the same container
 * rules otherwise (the .qen header's abi_version byte becomes 3). v4 modules
 * import QEAPP_IMPORT_API_V4 (abi_version byte 4) and add draw_text_weighted.
 * v5 modules import QEAPP_IMPORT_API_V5 (abi_version byte 5) and add
 * layout_split_weighted (proportional layout weight). v6 modules import
 * QEAPP_IMPORT_API_V6 (abi_version byte 6) and add measured/scalable text,
 * rounded surfaces and elevation for Material Design layouts. v7 modules import
 * QEAPP_IMPORT_API_V7 (abi_version byte 7) and add `now_ms`, app-private
 * write/list/remove storage and the optional on_tick callback. ABI v8 adds
 * shared OS clipboard, system IME and font-scale calls. ABI v9 adds
 * host-brokered TCP/UDP sockets gated on net.internet. ABI v10 adds the
 * OS-owned system overlay (download/toast pill) gated on ui.overlay. ABI v11
 * adds OS-brokered PCM playback/capture, volume and route control gated on
 * audio.playback / audio.capture. ABI v12 adds the OS-owned GPU service
 * (info + validated GPU jobs) gated on gpu.use. ABI v13 adds the host-brokered
 * HTTP/HTTPS and gRPC client service gated on net.internet (qeaf_web.h,
 * qeaf_rest.h, qeaf_grpc.h). ABI v14 adds the host-brokered Bluetooth scan and
 * RFCOMM service gated on bt.use (qeaf_bluetooth.h). The runtime passes the
 * matching frozen table to each module revision. */
#define QEAPP_IMPORT_API_V2 "qeaf_app_api_v2"
#define QEAPP_IMPORT_API_V3 "qeaf_app_api_v3"
#define QEAPP_IMPORT_API_V4 "qeaf_app_api_v4"
#define QEAPP_IMPORT_API_V5 "qeaf_app_api_v5"
#define QEAPP_IMPORT_API_V6 "qeaf_app_api_v6"
#define QEAPP_IMPORT_API_V7 "qeaf_app_api_v7"
#define QEAPP_IMPORT_API_V8 "qeaf_app_api_v8"
#define QEAPP_IMPORT_API_V9 "qeaf_app_api_v9"
#define QEAPP_IMPORT_API_V10 "qeaf_app_api_v10"
#define QEAPP_IMPORT_API_V11 "qeaf_app_api_v11"
#define QEAPP_IMPORT_API_V12 "qeaf_app_api_v12"
#define QEAPP_IMPORT_API_V13 "qeaf_app_api_v13"
#define QEAPP_IMPORT_API_V14 "qeaf_app_api_v14"

/* Maps a manifest permission string to its bit, or 0 when unknown. */
static inline uint32_t qeaf_permission_bit(const char *name)
{
    if(name == NULL) return 0u;
    if(strcmp(name, "ui.display") == 0) return QEAF_PERM_UI_DISPLAY;
    if(strcmp(name, "storage.read") == 0) return QEAF_PERM_STORAGE_READ;
    if(strcmp(name, "storage.write.app") == 0) return QEAF_PERM_STORAGE_WRITE_APP;
    if(strcmp(name, "input.receive") == 0) return QEAF_PERM_INPUT_RECEIVE;
    if(strcmp(name, "media.read") == 0) return QEAF_PERM_MEDIA_READ;
    if(strcmp(name, "net.internet") == 0) return QEAF_PERM_NET_INTERNET;
    if(strcmp(name, "ui.overlay") == 0) return QEAF_PERM_UI_OVERLAY;
    if(strcmp(name, "audio.playback") == 0) return QEAF_PERM_AUDIO_PLAYBACK;
    if(strcmp(name, "audio.capture") == 0) return QEAF_PERM_AUDIO_CAPTURE;
    if(strcmp(name, "gpu.use") == 0) return QEAF_PERM_GPU_USE;
    if(strcmp(name, "bt.use") == 0) return QEAF_PERM_BT_USE;
    return 0u;
}

/* Optional input event delivered to on_input(handle, event) between start and
 * pause. Coordinates are in the app canvas (720x1560 portrait). */
typedef enum {
    QEAF_INPUT_KEY = 1,
    QEAF_INPUT_TOUCH = 2,
} qeaf_input_type_t;

typedef struct {
    uint32_t type;     /* qeaf_input_type_t */
    uint32_t code;     /* key code, or touch pointer id */
    int32_t x;
    int32_t y;
    uint32_t pressed;  /* 1 = down, 0 = up */
} qeaf_input_event_t;

typedef void (QEAF_APP_CALL *qeapp_input_fn)(void *handle,
                                             const qeaf_input_event_t *event);

/* Optional v7 callback. now_ms is monotonic; dt_ms is the clamped time since
 * the previous tick. Return 0 to keep running, non-zero to request a stop. */
typedef int (QEAF_APP_CALL *qeapp_tick_fn)(void *handle, uint64_t now_ms,
                                            uint32_t dt_ms);

#endif /* VQEAF_QEAF_NATIVE_ABI_H */