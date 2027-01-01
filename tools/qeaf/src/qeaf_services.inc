/* ABI v11-v14 runtime tables for the LinuxViolet host.
 *
 * Included by qeaf_host.c just before the frozen g_api_v6 table. The v10
 * overlay table stays in qeaf_host.c; this file adds:
 *   v11 PCM audio service  - table slots gated on audio.playback/audio.capture
 *                            (no audio daemon is wired into qeaf-run yet, so a
 *                            permitted call reports QEAF_AUDIO_ERR_GENERIC);
 *   v12 GPU service        - table slots gated on gpu.use (no Turnip/KGSL job
 *                            path is wired into qeaf-run yet -> ERR_GENERIC);
 *   v13 HTTP/HTTPS + gRPC  - real client in qeaf_httpgrpc.inc;
 *   v14 Bluetooth          - real scan/RFCOMM in qeaf_bt.inc.
 */
#include "qeaf_httpgrpc.inc"
#include "qeaf_bt.inc"

/* ---------- ABI v11: PCM audio service (gated table slots) ---------- */

static int QEAF_APP_CALL api_audio_open(uint32_t direction, uint32_t rate,
                                        uint32_t channels)
{
    uint32_t perm;
    if (direction == QEAF_AUDIO_PLAYBACK) perm = QEAF_PERM_AUDIO_PLAYBACK;
    else if (direction == QEAF_AUDIO_CAPTURE) perm = QEAF_PERM_AUDIO_CAPTURE;
    else return QEAF_AUDIO_ERR_ARG;
    if (!(g_granted & perm)) return QEAF_AUDIO_ERR_PERM;
    if (rate < QEAF_AUDIO_RATE_MIN || rate > QEAF_AUDIO_RATE_MAX ||
        channels < QEAF_AUDIO_CHANNELS_MIN || channels > QEAF_AUDIO_CHANNELS_MAX)
        return QEAF_AUDIO_ERR_ARG;
    /* No OS audio service in this runtime build. */
    return QEAF_AUDIO_ERR_GENERIC;
}

static int QEAF_APP_CALL api_audio_write(int stream, const void *pcm,
                                         size_t bytes)
{
    if (!(g_granted & QEAF_PERM_AUDIO_PLAYBACK)) return QEAF_AUDIO_ERR_PERM;
    if (stream < 1 || stream > (int)QEAF_AUDIO_MAX_STREAMS)
        return QEAF_AUDIO_ERR_ID;
    if (bytes > 0 && pcm == NULL) return QEAF_AUDIO_ERR_ARG;
    return QEAF_AUDIO_ERR_GENERIC;
}

static int QEAF_APP_CALL api_audio_read(int stream, void *pcm, size_t cap)
{
    if (!(g_granted & QEAF_PERM_AUDIO_CAPTURE)) return QEAF_AUDIO_ERR_PERM;
    if (stream < 1 || stream > (int)QEAF_AUDIO_MAX_STREAMS)
        return QEAF_AUDIO_ERR_ID;
    if (cap > 0 && pcm == NULL) return QEAF_AUDIO_ERR_ARG;
    return QEAF_AUDIO_ERR_GENERIC;
}

static int QEAF_APP_CALL api_audio_close(int stream)
{
    if (!(g_granted & (QEAF_PERM_AUDIO_PLAYBACK | QEAF_PERM_AUDIO_CAPTURE)))
        return QEAF_AUDIO_ERR_PERM;
    if (stream < 1 || stream > (int)QEAF_AUDIO_MAX_STREAMS)
        return QEAF_AUDIO_ERR_ID;
    return QEAF_AUDIO_ERR_GENERIC;
}

static int QEAF_APP_CALL api_audio_set_volume(uint32_t level)
{
    if (!(g_granted & QEAF_PERM_AUDIO_PLAYBACK)) return QEAF_AUDIO_ERR_PERM;
    if (level > 100u) return QEAF_AUDIO_ERR_ARG;
    return QEAF_AUDIO_ERR_GENERIC;
}

static int QEAF_APP_CALL api_audio_get_volume(void)
{
    if (!(g_granted & QEAF_PERM_AUDIO_PLAYBACK)) return QEAF_AUDIO_ERR_PERM;
    return QEAF_AUDIO_ERR_GENERIC;
}

static int QEAF_APP_CALL api_audio_set_route(uint32_t route)
{
    if (!(g_granted & QEAF_PERM_AUDIO_PLAYBACK)) return QEAF_AUDIO_ERR_PERM;
    if (route > QEAF_AUDIO_ROUTE_VOICE) return QEAF_AUDIO_ERR_ARG;
    return QEAF_AUDIO_ERR_GENERIC;
}

static int QEAF_APP_CALL api_audio_status(char *out, size_t cap)
{
    if (!(g_granted & (QEAF_PERM_AUDIO_PLAYBACK | QEAF_PERM_AUDIO_CAPTURE)))
        return QEAF_AUDIO_ERR_PERM;
    if (out == NULL || cap == 0) return QEAF_AUDIO_ERR_ARG;
    out[0] = 0;
    return QEAF_AUDIO_ERR_GENERIC;
}

/* ---------- ABI v12: OS GPU service (gated table slots) ---------- */

static int QEAF_APP_CALL api_gpu_info(qeaf_gpu_info_t *out)
{
    if (!(g_granted & QEAF_PERM_GPU_USE)) return QEAF_GPU_ERR_PERM;
    if (out == NULL) return QEAF_GPU_ERR_ARG;
    memset(out, 0, sizeof(*out));
    out->size = sizeof(*out);
    /* No Turnip/KGSL job path in this runtime build. */
    return QEAF_GPU_ERR_GENERIC;
}

static int QEAF_APP_CALL api_gpu_fill_test(uint32_t size, uint32_t pattern,
                                           uint32_t *out_first)
{
    if (!(g_granted & QEAF_PERM_GPU_USE)) return QEAF_GPU_ERR_PERM;
    if (size == 0 || out_first == NULL) return QEAF_GPU_ERR_ARG;
    (void)pattern;
    return QEAF_GPU_ERR_GENERIC;
}

/* ---------- frozen tables ---------- */

#define QS_API_V6_FIELDS \
    api_log_utf8, api_draw_text, api_request_permission, api_read_file, api_free, \
    api_blit_pixels, api_read_file_part, api_draw_text_weighted, \
    api_layout_split_weighted, api_measure_text, api_draw_text_ex, \
    api_fill_rounded_rect, api_draw_elevation, api_write_file, api_list_dir, \
    api_remove_file, api_now_ms, api_clip_set_text, api_clip_set_uri, \
    api_clip_set_file, api_clip_peek, api_clip_count, api_clip_clear, \
    api_ime_request, api_ime_poll, api_ime_cancel, api_font_scale_percent, \
    api_net_resolve, api_net_open, api_net_state, api_net_send, api_net_recv, \
    api_net_close

#define QS_API_V10_FIELDS \
    api_overlay_show, api_overlay_update, api_overlay_hide, api_overlay_poll

#define QS_API_V11_FIELDS \
    api_audio_open, api_audio_write, api_audio_read, api_audio_close, \
    api_audio_set_volume, api_audio_get_volume, api_audio_set_route, \
    api_audio_status

#define QS_API_V12_FIELDS \
    api_gpu_info, api_gpu_fill_test

#define QS_API_V13_FIELDS \
    api_http_start, api_http_poll, api_http_status, api_http_header, \
    api_http_read, api_http_close, api_grpc_call, api_grpc_poll, \
    api_grpc_status, api_grpc_message, api_grpc_close

#define QS_API_V14_FIELDS \
    api_bt_info, api_bt_scan_start, api_bt_scan_poll, api_bt_scan_stop, \
    api_bt_open, api_bt_state, api_bt_send, api_bt_recv, api_bt_close

static const qeaf_app_api_v11 g_qs_api_v11 = {
    sizeof(qeaf_app_api_v11), VQEAF_APP_API_V11_VERSION,
    QS_API_V6_FIELDS, QS_API_V10_FIELDS, QS_API_V11_FIELDS,
};

static const qeaf_app_api_v12 g_qs_api_v12 = {
    sizeof(qeaf_app_api_v12), VQEAF_APP_API_V12_VERSION,
    QS_API_V6_FIELDS, QS_API_V10_FIELDS, QS_API_V11_FIELDS,
    QS_API_V12_FIELDS,
};

static const qeaf_app_api_v13 g_qs_api_v13 = {
    sizeof(qeaf_app_api_v13), VQEAF_APP_API_V13_VERSION,
    QS_API_V6_FIELDS, QS_API_V10_FIELDS, QS_API_V11_FIELDS,
    QS_API_V12_FIELDS, QS_API_V13_FIELDS,
};

static const qeaf_app_api_v14 g_qs_api_v14 = {
    sizeof(qeaf_app_api_v14), VQEAF_APP_API_V14_VERSION,
    QS_API_V6_FIELDS, QS_API_V10_FIELDS, QS_API_V11_FIELDS,
    QS_API_V12_FIELDS, QS_API_V13_FIELDS, QS_API_V14_FIELDS,
};

const qeaf_app_api_v11 *qeaf_host_api_v11(void)
{
    return &g_qs_api_v11;
}

const qeaf_app_api_v12 *qeaf_host_api_v12(void)
{
    return &g_qs_api_v12;
}

const qeaf_app_api_v13 *qeaf_host_api_v13(void)
{
    return &g_qs_api_v13;
}

const qeaf_app_api_v14 *qeaf_host_api_v14(void)
{
    return &g_qs_api_v14;
}

/* Drops live v13/v14 handles when the runtime (re)initialises the host. */
static void services_reset_all(void)
{
    qs_web_grpc_reset();
    qs_bt_reset();
}
