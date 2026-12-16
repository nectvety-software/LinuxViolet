/* Shared QEAF OS services (ABI v8): clipboard, system IME and font scale.
 *
 * Apps include the stable v6 prefix type and use these small wrappers. On a
 * v6/v7 host, every new operation degrades explicitly: mutating/reading the
 * clipboard and requesting the IME return -1, clipboard count returns 0, and
 * font scale defaults to 100 percent. No app-owned keyboard or clipboard is
 * provided here.
 */
#ifndef VQEAF_QEAF_OS_SERVICES_H
#define VQEAF_QEAF_OS_SERVICES_H

#include "qeaf_api.h"

static inline const qeaf_app_api_v8 *qeaf_os_services_v8(
    const qeaf_app_api_v6 *api)
{
    return qeaf_api_v8(api);
}

static inline int qeaf_clip_set_text(const qeaf_app_api_v6 *api,
                                     const char *utf8)
{
    const qeaf_app_api_v8 *v8 = qeaf_os_services_v8(api);
    return v8 && v8->clip_set_text ? v8->clip_set_text(utf8) : -1;
}

static inline int qeaf_clip_set_uri(const qeaf_app_api_v6 *api,
                                    const char *uri)
{
    const qeaf_app_api_v8 *v8 = qeaf_os_services_v8(api);
    return v8 && v8->clip_set_uri ? v8->clip_set_uri(uri) : -1;
}

static inline int qeaf_clip_set_file(const qeaf_app_api_v6 *api,
                                     const char *path)
{
    const qeaf_app_api_v8 *v8 = qeaf_os_services_v8(api);
    return v8 && v8->clip_set_file ? v8->clip_set_file(path) : -1;
}

/* Returns QEAF_CLIP_* (>0), 0 for empty/no matching kind, or -1 on error. */
static inline int qeaf_clip_peek(const qeaf_app_api_v6 *api, int want_kind,
                                 char *out, size_t cap)
{
    const qeaf_app_api_v8 *v8 = qeaf_os_services_v8(api);
    return v8 && v8->clip_peek ? v8->clip_peek(want_kind, out, cap) : -1;
}

static inline int qeaf_clip_count(const qeaf_app_api_v6 *api)
{
    const qeaf_app_api_v8 *v8 = qeaf_os_services_v8(api);
    return v8 && v8->clip_count ? v8->clip_count() : 0;
}

/* Intended for a user-visible system clipboard manager, not app cleanup. */
static inline void qeaf_clip_clear(const qeaf_app_api_v6 *api)
{
    const qeaf_app_api_v8 *v8 = qeaf_os_services_v8(api);
    if(v8 && v8->clip_clear) v8->clip_clear();
}

/* Request returns a positive request id, or -1 when the system IME is not
 * available. Poll: 0 waiting, 1 complete (UTF-8 in out), -1 cancelled/error. */
static inline int qeaf_ime_request(const qeaf_app_api_v6 *api,
                                   qeaf_ime_kind_t kind,
                                   const char *initial_utf8)
{
    const qeaf_app_api_v8 *v8 = qeaf_os_services_v8(api);
    return v8 && v8->ime_request
        ? v8->ime_request(kind, initial_utf8) : -1;
}

static inline int qeaf_ime_poll(const qeaf_app_api_v6 *api,
                                char *out, size_t cap)
{
    const qeaf_app_api_v8 *v8 = qeaf_os_services_v8(api);
    return v8 && v8->ime_poll ? v8->ime_poll(out, cap) : -1;
}

static inline void qeaf_ime_cancel(const qeaf_app_api_v6 *api)
{
    const qeaf_app_api_v8 *v8 = qeaf_os_services_v8(api);
    if(v8 && v8->ime_cancel) v8->ime_cancel();
}

static inline int qeaf_font_scale_percent(const qeaf_app_api_v6 *api)
{
    const qeaf_app_api_v8 *v8 = qeaf_os_services_v8(api);
    if(!v8 || !v8->font_scale_percent) return 100;
    int percent = v8->font_scale_percent();
    return percent >= 85 && percent <= 150 ? percent : 100;
}

#endif
