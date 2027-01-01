/* qeaf_permissions.h - QEAF permission catalog and policy helpers.
 *
 * LinuxViolet grants a QEAPP only the permissions its manifest declares:
 * tools/qeaf's qeaf_host_permissions() turns the manifest array into a
 * bitmask and request_permission() answers from it. ABI v11 exposes nine
 * capabilities:
 *
 *   ui.display  storage.read  storage.write.app  input.receive
 *   media.read  net.internet  ui.overlay
 *   audio.playback  audio.capture
 *
 * The catalog below also models the permission classes a richer OS surface
 * uses, matching the install-time / runtime (dangerous) / special split:
 * camera, microphone, location, notifications, nearby devices, media
 * collections, contacts, calendar, phone and SMS. Entries without a service
 * behind them have bit 0: the helpers report "unavailable" instead of
 * pretending the permission exists.
 *
 * What ABI v11 does NOT implement (stated here so an app cannot assume it):
 * per-permission dialogs, "only this time", auto-reset and privacy
 * indicators. `qeaf_perm_needs_dialog()`/`_is_one_time()`/`_shows_indicator()`
 * describe the policy table a settings UI would show; the current runtime
 * grants everything from the manifest at install time.
 *
 * Header-only C11, freestanding: no libc beyond the ABI header, no heap.
 */
#ifndef VQEAF_QEAF_PERMISSIONS_H
#define VQEAF_QEAF_PERMISSIONS_H

#include <stdint.h>

#include "qeaf_api.h"
#include "qeaf_native_abi.h"

/* Permission class, the model the OS settings screen presents. */
#define QEAF_PERM_CLASS_INSTALL 0u   /* granted at install, no dialog */
#define QEAF_PERM_CLASS_RUNTIME 1u   /* dangerous: dialog while running */
#define QEAF_PERM_CLASS_SPECIAL 2u   /* user must enable it in Settings */

/* Functional group, used to batch a single dialog per feature. */
#define QEAF_PERM_GROUP_DISPLAY 0u
#define QEAF_PERM_GROUP_STORAGE 1u
#define QEAF_PERM_GROUP_INPUT 2u
#define QEAF_PERM_GROUP_MEDIA 3u
#define QEAF_PERM_GROUP_NETWORK 4u
#define QEAF_PERM_GROUP_CAMERA 5u
#define QEAF_PERM_GROUP_MICROPHONE 6u
#define QEAF_PERM_GROUP_LOCATION 7u
#define QEAF_PERM_GROUP_NOTIFICATIONS 8u
#define QEAF_PERM_GROUP_NEARBY 9u
#define QEAF_PERM_GROUP_CONTACTS 10u
#define QEAF_PERM_GROUP_CALENDAR 11u
#define QEAF_PERM_GROUP_PHONE 12u
#define QEAF_PERM_GROUP_SMS 13u
#define QEAF_PERM_GROUP_SPECIAL 14u

/* Auto-reset: a runtime permission unused for this long is revoked. */
#define QEAF_PERM_AUTO_RESET_DAYS 90u

typedef struct {
    const char *name;      /* manifest string */
    const char *label;     /* short human label */
    uint32_t bit;          /* qeaf_permission_t bit; 0 = not in this ABI */
    uint8_t group;         /* QEAF_PERM_GROUP_* */
    uint8_t klass;         /* QEAF_PERM_CLASS_* */
    uint8_t one_time;      /* supports "only this time" */
    uint8_t indicator;     /* camera/mic privacy indicator */
} qeaf_perm_info_t;

/* The ABI capabilities first (bit != 0), then the modelled catalog. */
static const qeaf_perm_info_t qeaf_perm_catalog[] = {
    { "ui.display",        "Hiển thị",          QEAF_PERM_UI_DISPLAY,
      QEAF_PERM_GROUP_DISPLAY, QEAF_PERM_CLASS_INSTALL, 0, 0 },
    { "input.receive",     "Nhận thao tác",      QEAF_PERM_INPUT_RECEIVE,
      QEAF_PERM_GROUP_INPUT, QEAF_PERM_CLASS_INSTALL, 0, 0 },
    { "storage.read",      "Đọc bộ nhớ",         QEAF_PERM_STORAGE_READ,
      QEAF_PERM_GROUP_STORAGE, QEAF_PERM_CLASS_RUNTIME, 0, 0 },
    { "storage.write.app", "Ghi dữ liệu app",    QEAF_PERM_STORAGE_WRITE_APP,
      QEAF_PERM_GROUP_STORAGE, QEAF_PERM_CLASS_RUNTIME, 0, 0 },
    { "media.read",        "Đọc media",          QEAF_PERM_MEDIA_READ,
      QEAF_PERM_GROUP_MEDIA, QEAF_PERM_CLASS_RUNTIME, 0, 0 },
    { "net.internet",      "Internet",           QEAF_PERM_NET_INTERNET,
      QEAF_PERM_GROUP_NETWORK, QEAF_PERM_CLASS_RUNTIME, 0, 0 },
    { "ui.overlay",        "Lớp phủ hệ thống",  QEAF_PERM_UI_OVERLAY,
      QEAF_PERM_GROUP_DISPLAY, QEAF_PERM_CLASS_INSTALL, 0, 0 },
    { "audio.playback",    "Phát âm thanh",     QEAF_PERM_AUDIO_PLAYBACK,
      QEAF_PERM_GROUP_MEDIA, QEAF_PERM_CLASS_INSTALL, 0, 0 },
    { "audio.capture",     "Ghi âm thanh",      QEAF_PERM_AUDIO_CAPTURE,
      QEAF_PERM_GROUP_MICROPHONE, QEAF_PERM_CLASS_RUNTIME, 0, 0 },
    { "gpu.use",           "Đồ họa GPU",         QEAF_PERM_GPU_USE,
      QEAF_PERM_GROUP_DISPLAY, QEAF_PERM_CLASS_INSTALL, 0, 0 },
    { "bt.use",            "Bluetooth",          QEAF_PERM_BT_USE,
      QEAF_PERM_GROUP_NEARBY, QEAF_PERM_CLASS_RUNTIME, 0, 0 },

    /* Modelled for a future OS surface; bit 0 means this ABI cannot grant it. */
    { "camera",            "Máy ảnh",            0u,
      QEAF_PERM_GROUP_CAMERA, QEAF_PERM_CLASS_RUNTIME, 1, 1 },
    { "record_audio",      "Micrô",              0u,
      QEAF_PERM_GROUP_MICROPHONE, QEAF_PERM_CLASS_RUNTIME, 1, 1 },
    { "location.fine",     "Vị trí chính xác",   0u,
      QEAF_PERM_GROUP_LOCATION, QEAF_PERM_CLASS_RUNTIME, 1, 0 },
    { "location.coarse",   "Vị trí gần đúng",    0u,
      QEAF_PERM_GROUP_LOCATION, QEAF_PERM_CLASS_RUNTIME, 1, 0 },
    { "background.location", "Vị trí nền",       0u,
      QEAF_PERM_GROUP_LOCATION, QEAF_PERM_CLASS_SPECIAL, 0, 0 },
    { "post_notifications", "Thông báo",         0u,
      QEAF_PERM_GROUP_NOTIFICATIONS, QEAF_PERM_CLASS_RUNTIME, 0, 0 },
    { "nearby_devices",    "Thiết bị ở gần",     0u,
      QEAF_PERM_GROUP_NEARBY, QEAF_PERM_CLASS_RUNTIME, 0, 0 },
    { "read_media_images", "Đọc ảnh",            0u,
      QEAF_PERM_GROUP_MEDIA, QEAF_PERM_CLASS_RUNTIME, 0, 0 },
    { "read_media_video",  "Đọc video",          0u,
      QEAF_PERM_GROUP_MEDIA, QEAF_PERM_CLASS_RUNTIME, 0, 0 },
    { "read_media_audio",  "Đọc âm thanh",       0u,
      QEAF_PERM_GROUP_MEDIA, QEAF_PERM_CLASS_RUNTIME, 0, 0 },
    { "contacts.read",     "Danh bạ",            0u,
      QEAF_PERM_GROUP_CONTACTS, QEAF_PERM_CLASS_RUNTIME, 0, 0 },
    { "calendar.read",     "Lịch",               0u,
      QEAF_PERM_GROUP_CALENDAR, QEAF_PERM_CLASS_RUNTIME, 0, 0 },
    { "call_log.read",     "Nhật ký cuộc gọi",   0u,
      QEAF_PERM_GROUP_PHONE, QEAF_PERM_CLASS_RUNTIME, 0, 0 },
    { "sms.read",          "SMS",                0u,
      QEAF_PERM_GROUP_SMS, QEAF_PERM_CLASS_RUNTIME, 0, 0 },
    { "settings.accessibility", "Trợ năng",      0u,
      QEAF_PERM_GROUP_SPECIAL, QEAF_PERM_CLASS_SPECIAL, 0, 0 },
    { "manage.external_storage", "Quản lý bộ nhớ", 0u,
      QEAF_PERM_GROUP_SPECIAL, QEAF_PERM_CLASS_SPECIAL, 0, 0 },
};

#define QEAF_PERM_CATALOG_COUNT \
    ((int32_t)(sizeof(qeaf_perm_catalog) / sizeof(qeaf_perm_catalog[0])))

/* Catalog entry for a manifest string, or NULL when unknown. */
static inline const qeaf_perm_info_t *qeaf_perm_info(const char *name)
{
    if(name == NULL) return NULL;
    for(int32_t i = 0; i < QEAF_PERM_CATALOG_COUNT; i++) {
        const qeaf_perm_info_t *info = &qeaf_perm_catalog[i];
        const char *a = info->name;
        const char *b = name;
        while(*a != '\0' && *a == *b) { a++; b++; }
        if(*a == '\0' && *b == '\0') return info;
    }
    return NULL;
}

/* OR of the ABI bits for a manifest permission list; unknown and
 * not-yet-available names contribute nothing. */
static inline uint32_t qeaf_perm_mask(const char *const *names, int32_t count)
{
    uint32_t mask = 0u;
    if(names == NULL || count <= 0) return 0u;
    for(int32_t i = 0; i < count; i++) {
        const qeaf_perm_info_t *info = qeaf_perm_info(names[i]);
        if(info != NULL) mask |= info->bit;
    }
    return mask;
}

/* 1 when the granted mask contains the permission. Unknown names and
 * permissions this ABI cannot grant are 0 (denied), never a fake grant. */
static inline int qeaf_perm_granted(uint32_t granted, const char *name)
{
    const qeaf_perm_info_t *info = qeaf_perm_info(name);
    if(info == NULL || info->bit == 0u) return 0;
    return (granted & info->bit) != 0u;
}

/* 1 when this ABI has a runtime service that can grant the permission. */
static inline int qeaf_perm_available(const char *name)
{
    const qeaf_perm_info_t *info = qeaf_perm_info(name);
    return info != NULL && info->bit != 0u;
}

static inline const char *qeaf_perm_class_name(uint32_t klass)
{
    switch(klass) {
    case QEAF_PERM_CLASS_INSTALL: return "install";
    case QEAF_PERM_CLASS_RUNTIME: return "runtime";
    case QEAF_PERM_CLASS_SPECIAL: return "special";
    default: return "unknown";
    }
}

/* A runtime permission that exists in this ABI needs a dialog. */
static inline int qeaf_perm_needs_dialog(const char *name)
{
    const qeaf_perm_info_t *info = qeaf_perm_info(name);
    if(info == NULL || info->bit == 0u) return 0;
    return info->klass == QEAF_PERM_CLASS_RUNTIME;
}

/* A special permission is enabled by the user in system Settings. */
static inline int qeaf_perm_needs_settings(const char *name)
{
    const qeaf_perm_info_t *info = qeaf_perm_info(name);
    return info != NULL && info->klass == QEAF_PERM_CLASS_SPECIAL;
}

static inline int qeaf_perm_is_one_time(const char *name)
{
    const qeaf_perm_info_t *info = qeaf_perm_info(name);
    return info != NULL && info->one_time != 0u;
}

static inline int qeaf_perm_shows_indicator(const char *name)
{
    const qeaf_perm_info_t *info = qeaf_perm_info(name);
    return info != NULL && info->indicator != 0u;
}

/* Requests a permission from the runtime. ABI v9 answers from the manifest
 * grant; -1 means denied or no request entry. */
static inline int qeaf_perm_request(const qeaf_app_api_v6 *api,
                                    const char *name)
{
    if(api == NULL || api->request_permission == NULL || name == NULL)
        return -1;
    return api->request_permission(name);
}

/* Auto-reset policy: revoke runtime grants after this many idle days. */
static inline int qeaf_perm_should_auto_reset(uint32_t idle_days)
{
    return idle_days >= QEAF_PERM_AUTO_RESET_DAYS;
}

#endif /* VQEAF_QEAF_PERMISSIONS_H */
