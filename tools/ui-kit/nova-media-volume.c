/* Media playback volume library — see nova-media-volume.h. */
#include "nova-media-volume.h"
#include "nova-volume.h"

#include <stdlib.h>
#include <string.h>

static int mvol_ramp_inited;
static int mvol_ramp_gain = NV_MVOL_GAIN_UNITY;

static int mvol_clamp_level(int level)
{
    if (level < 0) return 0;
    if (level > 100) return 100;
    return level;
}

int nv_mvol_level(void)
{
    int lvl = nv_vol_get_level(NV_VOL_STREAM_MEDIA);
    if (lvl < 0) lvl = 0;
    if (lvl > 100) lvl = 100;
    if (nv_vol_is_muted() && lvl > 0) return 0;
    return lvl;
}

int nv_mvol_muted(void)
{
    return nv_vol_is_muted();
}

int nv_mvol_set_level(int level)
{
    int lvl = mvol_clamp_level(level);
    return nv_vol_set_level(NV_VOL_STREAM_MEDIA, lvl, 1);
}

int nv_mvol_adjust(int delta)
{
    return nv_vol_adjust(NV_VOL_STREAM_MEDIA, delta, 1);
}

void nv_mvol_set_active(int active)
{
    if (active)
        nv_vol_active_acquire(NV_VOL_STREAM_MEDIA);
    else
        nv_vol_active_release(NV_VOL_STREAM_MEDIA);
    nv_vol_apply_all();
}

int nv_mvol_is_active(void)
{
    return nv_vol_stream_active(NV_VOL_STREAM_MEDIA);
}

const char *nv_mvol_pcm_device(void)
{
    const char *dev = getenv("NOVA_MEDIA_PCM");
    return (dev && *dev) ? dev : "mediaplay";
}

int nv_mvol_gain_q15_from_level(int level)
{
    level = mvol_clamp_level(level);
    return (level * NV_MVOL_GAIN_UNITY + 50) / 100;
}

int nv_mvol_gain_q15(void)
{
    return nv_mvol_gain_q15_from_level(nv_mvol_level());
}

void nv_mvol_reset(void)
{
    mvol_ramp_inited = 0;
    mvol_ramp_gain = NV_MVOL_GAIN_UNITY;
}

static int16_t mvol_scale_sample(int16_t s, int gain_q15)
{
    if (gain_q15 >= NV_MVOL_GAIN_UNITY) return s;
    if (gain_q15 <= 0) return 0;
    int32_t v = (int32_t)s * (int32_t)gain_q15;
    if (v >= 0)
        v = (v + (1 << 14)) >> 15;
    else
        v = -(((-v) + (1 << 14)) >> 15);
    if (v > 32767) v = 32767;
    if (v < -32768) v = -32768;
    return (int16_t)v;
}

static void mvol_scale_const(int16_t *samples, size_t sample_count, int gain)
{
    if (gain >= NV_MVOL_GAIN_UNITY) return;
    if (gain <= 0) {
        memset(samples, 0, sample_count * sizeof(int16_t));
        return;
    }
    for (size_t i = 0; i < sample_count; i++)
        samples[i] = mvol_scale_sample(samples[i], gain);
}

void nv_mvol_apply_level_s16(int16_t *samples, size_t frames, int channels,
                             int level)
{
    if (!samples || frames == 0 || channels <= 0) return;
    size_t total = frames * (size_t)channels;
    mvol_scale_const(samples, total, nv_mvol_gain_q15_from_level(level));
}

void nv_mvol_process_s16(int16_t *samples, size_t frames, int channels)
{
    if (!samples || frames == 0 || channels <= 0) return;
    int ch = channels;
    size_t total = frames * (size_t)ch;
    int target = nv_mvol_gain_q15();
    if (!mvol_ramp_inited) {
        mvol_ramp_inited = 1;
        mvol_ramp_gain = target;
    }
    int cur = mvol_ramp_gain;
    if (cur == target) {
        mvol_scale_const(samples, total, target);
        return;
    }
    int delta = target - cur;
    size_t f = 0;
    for (; f < frames; f++) {
        int g = cur + (int)(((int64_t)delta * (int64_t)(f + 1)) /
                            (int64_t)frames);
        if (g >= NV_MVOL_GAIN_UNITY) {
            mvol_ramp_gain = target;
            return; /* rest untouched */
        }
        int16_t *p = samples + f * (size_t)ch;
        for (int c = 0; c < ch; c++)
            p[c] = mvol_scale_sample(p[c], g);
    }
    mvol_ramp_gain = target;
}
