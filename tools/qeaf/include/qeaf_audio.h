/* QEAF OS audio service wrappers (framework API v11).
 *
 * Use the stable v6 prefix type and these inline wrappers. On a v10-or-older
 * host the audio calls are unavailable and return QEAF_AUDIO_ERR_GENERIC;
 * check qeaf_audio_has_service() once if the app wants to hide transport UI.
 *
 * The service brokers raw signed 16-bit little-endian PCM frames:
 *
 *   int stream = qeaf_audio_open(api, QEAF_AUDIO_PLAYBACK, 48000, 2);
 *   qeaf_audio_write(api, stream, pcm, bytes);   // non-blocking, on_tick
 *   qeaf_audio_close(api, stream);
 *
 * Permissions: audio.playback for playback/volume/route, audio.capture for
 * capture. There is no decoder in the ABI; PCM is decoded by the app.
 */
#ifndef VQEAF_QEAF_AUDIO_H
#define VQEAF_QEAF_AUDIO_H

#include "qeaf_api.h"

static inline const qeaf_app_api_v11 *qeaf_audio_v11(
    const qeaf_app_api_v6 *api)
{
    return qeaf_api_v11(api);
}

static inline int qeaf_audio_has_service(const qeaf_app_api_v6 *api)
{
    const qeaf_app_api_v11 *v11 = qeaf_audio_v11(api);
    return v11 != NULL && v11->audio_open != NULL &&
           v11->audio_write != NULL && v11->audio_read != NULL &&
           v11->audio_close != NULL;
}

static inline int qeaf_audio_open(const qeaf_app_api_v6 *api,
                                  qeaf_audio_direction_t direction,
                                  uint32_t rate, uint32_t channels)
{
    const qeaf_app_api_v11 *v11 = qeaf_audio_v11(api);
    if(v11 == NULL || v11->audio_open == NULL) return QEAF_AUDIO_ERR_GENERIC;
    return v11->audio_open((uint32_t)direction, rate, channels);
}

static inline int qeaf_audio_write(const qeaf_app_api_v6 *api, int stream,
                                   const void *pcm, size_t bytes)
{
    const qeaf_app_api_v11 *v11 = qeaf_audio_v11(api);
    if(v11 == NULL || v11->audio_write == NULL || pcm == NULL)
        return QEAF_AUDIO_ERR_GENERIC;
    return v11->audio_write(stream, pcm, bytes);
}

static inline int qeaf_audio_read(const qeaf_app_api_v6 *api, int stream,
                                  void *pcm, size_t cap)
{
    const qeaf_app_api_v11 *v11 = qeaf_audio_v11(api);
    if(v11 == NULL || v11->audio_read == NULL || pcm == NULL)
        return QEAF_AUDIO_ERR_GENERIC;
    return v11->audio_read(stream, pcm, cap);
}

static inline int qeaf_audio_close(const qeaf_app_api_v6 *api, int stream)
{
    const qeaf_app_api_v11 *v11 = qeaf_audio_v11(api);
    if(v11 == NULL || v11->audio_close == NULL) return QEAF_AUDIO_ERR_GENERIC;
    return v11->audio_close(stream);
}

static inline int qeaf_audio_set_volume(const qeaf_app_api_v6 *api,
                                        uint32_t level)
{
    const qeaf_app_api_v11 *v11 = qeaf_audio_v11(api);
    if(v11 == NULL || v11->audio_set_volume == NULL)
        return QEAF_AUDIO_ERR_GENERIC;
    return v11->audio_set_volume(level);
}

static inline int qeaf_audio_get_volume(const qeaf_app_api_v6 *api)
{
    const qeaf_app_api_v11 *v11 = qeaf_audio_v11(api);
    if(v11 == NULL || v11->audio_get_volume == NULL)
        return QEAF_AUDIO_ERR_GENERIC;
    return v11->audio_get_volume();
}

static inline int qeaf_audio_set_route(const qeaf_app_api_v6 *api,
                                       qeaf_audio_route_t route)
{
    const qeaf_app_api_v11 *v11 = qeaf_audio_v11(api);
    if(v11 == NULL || v11->audio_set_route == NULL)
        return QEAF_AUDIO_ERR_GENERIC;
    return v11->audio_set_route((uint32_t)route);
}

static inline int qeaf_audio_status(const qeaf_app_api_v6 *api,
                                    char *out, size_t cap)
{
    const qeaf_app_api_v11 *v11 = qeaf_audio_v11(api);
    if(v11 == NULL || v11->audio_status == NULL || out == NULL || cap == 0)
        return QEAF_AUDIO_ERR_GENERIC;
    return v11->audio_status(out, cap);
}

#endif /* VQEAF_QEAF_AUDIO_H */
