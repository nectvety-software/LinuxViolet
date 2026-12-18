/* Ringtone/alarm control component — see nova-alert.h. */
#define _GNU_SOURCE
#include "nova-alert.h"
#include "nova-volume.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define ALERT_SR 44100
#define ALERT_PATH_MAX 512

/* ---------------- built-in tones ---------------- */

struct alert_note {
    double freq;
    int start_ms;
    int dur_ms;
    double amp;
};

struct alert_pattern {
    int total_ms;
    int nnotes;
    const struct alert_note *notes;
};

static const struct alert_note tone_chime_notes[] = {
    { 523.25,  0,    780, 0.52 },
    { 659.25,  320,  780, 0.52 },
    { 783.99,  640,  780, 0.52 },
    { 1046.50, 960,  1300, 0.56 },
};
static const struct alert_note tone_notify_notes[] = {
    { 987.77,  0,   120, 0.58 },
    { 987.77,  190, 120, 0.58 },
    { 1318.51, 380, 190, 0.52 },
};
static const struct alert_note tone_alarm_notes[] = {
    { 880.00, 0,    360, 0.56 },
    { 660.00, 400,  360, 0.56 },
    { 880.00, 800,  360, 0.56 },
    { 660.00, 1200, 360, 0.56 },
};
static const struct alert_note tone_urgent_notes[] = {
    { 1046.50, 0,   160, 0.58 },
    { 880.00,  210, 160, 0.58 },
    { 1046.50, 420, 160, 0.58 },
    { 880.00,  630, 160, 0.58 },
    { 1046.50, 840, 160, 0.58 },
    { 880.00,  990, 160, 0.58 },
};

static const struct alert_pattern alert_patterns[] = {
    { 0, 0, NULL },
    { 2400, 4, tone_chime_notes },
    { 820,  3, tone_notify_notes },
    { 1600, 4, tone_alarm_notes },
    { 1200, 6, tone_urgent_notes },
};

static int alert_kind_valid(int kind)
{
    return kind == NV_ALERT_RING || kind == NV_ALERT_ALARM;
}

static int alert_default_tone(int kind)
{
    return kind == NV_ALERT_ALARM ? NV_ALERT_TONE_ALARM : NV_ALERT_TONE_CHIME;
}

static int alert_resolve_tone(int kind, int tone)
{
    if (tone == NV_ALERT_TONE_DEFAULT || tone == 0)
        return alert_default_tone(kind);
    if (tone < NV_ALERT_TONE_CHIME || tone > NV_ALERT_TONE_URGENT)
        return -1;
    return tone;
}

static const char *alert_env(const char *name, const char *def)
{
    const char *v = getenv(name);
    return (v && *v) ? v : def;
}

static const char *alert_state_dir(void)
{
    return alert_env("NV_VOLUME_STATE_DIR", "/opt/state");
}

static const char *alert_aplay(void)
{
    return alert_env("NV_ALERT_APLAY", "/usr/bin/aplay");
}

static const char *alert_mpg123(void)
{
    return alert_env("NV_ALERT_MPG123", "/usr/bin/mpg123");
}

static const char *alert_pcm_name(int kind)
{
    return kind == NV_ALERT_ALARM
         ? alert_env("NV_ALERT_PCM_ALARM", "alarm")
         : alert_env("NV_ALERT_PCM_RING", "ring");
}

static const char *alert_tmp_dir(void)
{
    return alert_env("NV_ALERT_TMP_DIR", "/tmp");
}

const char *nv_alert_kind_key(int kind)
{
    if (kind == NV_ALERT_RING) return "ring";
    if (kind == NV_ALERT_ALARM) return "alarm";
    return "";
}

const char *nv_alert_tone_key(int tone)
{
    switch (tone) {
    case NV_ALERT_TONE_CHIME: return "chime";
    case NV_ALERT_TONE_NOTIFY: return "notify";
    case NV_ALERT_TONE_ALARM: return "alarm";
    case NV_ALERT_TONE_URGENT: return "urgent";
    default: return "default";
    }
}

/* ---------------- WAV tone generation ---------------- */

static void wav_put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static void wav_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static void alert_make_header(uint8_t h[44], uint32_t data_bytes)
{
    memcpy(h + 0, "RIFF", 4);
    wav_put32(h + 4, 36u + data_bytes);
    memcpy(h + 8, "WAVE", 4);
    memcpy(h + 12, "fmt ", 4);
    wav_put32(h + 16, 16);
    wav_put16(h + 20, 1);              /* PCM */
    wav_put16(h + 22, 2);              /* stereo */
    wav_put32(h + 24, ALERT_SR);
    wav_put32(h + 28, ALERT_SR * 4u);  /* byte rate */
    wav_put16(h + 32, 4);              /* block align */
    wav_put16(h + 34, 16);             /* bits/sample */
    memcpy(h + 36, "data", 4);
    wav_put32(h + 40, data_bytes);
}

static int alert_generate_tone(int tone, char *out, size_t cap)
{
    const struct alert_pattern *pat = &alert_patterns[tone];
    char tmp[ALERT_PATH_MAX], final[ALERT_PATH_MAX];
    snprintf(final, sizeof(final), "%s/nova-alert-tone-%d.wav",
             alert_tmp_dir(), tone);
    /* Reuse a cached, plausible WAV. */
    struct stat st;
    if (stat(final, &st) == 0 && st.st_size ==
        (off_t)(44 + (long long)pat->total_ms * ALERT_SR / 1000 * 4)) {
        snprintf(out, cap, "%s", final);
        return 0;
    }
    snprintf(tmp, sizeof(tmp), "%s/nova-alert-tone-%d.%ld.tmp",
             alert_tmp_dir(), tone, (long)getpid());
    FILE *f = fopen(tmp, "wb");
    if (!f) return NV_ALERT_ERR_SPAWN;
    long frames = (long)pat->total_ms * ALERT_SR / 1000;
    uint8_t hdr[44];
    alert_make_header(hdr, (uint32_t)(frames * 4));
    if (fwrite(hdr, 1, sizeof(hdr), f) != sizeof(hdr)) {
        fclose(f);
        unlink(tmp);
        return NV_ALERT_ERR_SPAWN;
    }
    uint8_t chunk[4096];
    size_t used = 0;
    for (long i = 0; i < frames; i++) {
        double tms = (double)i * 1000.0 / (double)ALERT_SR;
        double s = 0.0;
        for (int n = 0; n < pat->nnotes; n++) {
            const struct alert_note *nt = &pat->notes[n];
            double tn = tms - (double)nt->start_ms;
            if (tn < 0.0 || tn >= (double)nt->dur_ms) continue;
            double env = tn < 8.0 ? tn / 8.0 : 1.0;
            double left = (double)nt->dur_ms - tn;
            if (left < 10.0) env *= left / 10.0;
            env *= exp(-2.4 * tn / (double)nt->dur_ms);
            double ph = 2.0 * M_PI * nt->freq * tn / 1000.0;
            double w = sin(ph) + 0.18 * sin(2.0 * ph) + 0.07 * sin(3.0 * ph);
            s += w * env * nt->amp;
        }
        if (s > 1.0) s = 1.0;
        if (s < -1.0) s = -1.0;
        int16_t v = (int16_t)(s * 32767.0);
        uint16_t u = (uint16_t)v;
        chunk[used++] = (uint8_t)(u & 0xFF);
        chunk[used++] = (uint8_t)((u >> 8) & 0xFF);
        chunk[used++] = (uint8_t)(u & 0xFF);
        chunk[used++] = (uint8_t)((u >> 8) & 0xFF);
        if (used >= sizeof(chunk)) {
            if (fwrite(chunk, 1, used, f) != used) {
                fclose(f); unlink(tmp);
                return NV_ALERT_ERR_SPAWN;
            }
            used = 0;
        }
    }
    if (used && fwrite(chunk, 1, used, f) != used) {
        fclose(f); unlink(tmp);
        return NV_ALERT_ERR_SPAWN;
    }
    fclose(f);
    if (rename(tmp, final) != 0) {
        unlink(tmp);
        return NV_ALERT_ERR_SPAWN;
    }
    snprintf(out, cap, "%s", final);
    return 0;
}

/* ---------------- sound spec / file type ---------------- */

static int alert_ends_with(const char *s, const char *suffix)
{
    size_t a = strlen(s), b = strlen(suffix);
    if (a < b) return 0;
    for (size_t i = 0; i < b; i++) {
        char c = s[a - b + i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != suffix[i]) return 0;
    }
    return 1;
}

/* 1 = WAV (aplay), 2 = MP3 (mpg123), 0 = unsupported. */
static int alert_audio_kind(const char *path)
{
    if (!path || !*path) return 0;
    if (alert_ends_with(path, ".wav")) return 1;
    if (alert_ends_with(path, ".mp3")) return 2;
    return 0;
}

static int alert_parse_int(const char *p, int *out)
{
    while (*p == ' ' || *p == '\t') p++;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    if (*p < '0' || *p > '9') return 0;
    int v = 0;
    while (*p >= '0' && *p <= '9') {
        if (v < 100000) v = v * 10 + (*p - '0');
        p++;
    }
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p) return 0;
    *out = neg ? -v : v;
    return 1;
}

static void alert_sound_file(int kind, char *buf, size_t cap)
{
    snprintf(buf, cap, "%s/alert_%s_sound", alert_state_dir(),
             nv_alert_kind_key(kind));
}

static void alert_trim(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' ||
                 s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = 0;
    size_t i = 0;
    while (s[i] == ' ' || s[i] == '\t') i++;
    if (i) memmove(s, s + i, strlen(s + i) + 1);
}

static void alert_default_spec(int kind, char *out, size_t cap)
{
    snprintf(out, cap, "tone:%d", alert_default_tone(kind));
}

static int alert_read_spec(int kind, char *out, size_t cap)
{
    char path[ALERT_PATH_MAX];
    alert_sound_file(kind, path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (f) {
        if (fgets(out, (int)cap, f)) {
            alert_trim(out);
            fclose(f);
            if (out[0]) return 0;
        } else {
            fclose(f);
        }
    }
    alert_default_spec(kind, out, cap);
    return 0;
}

static int alert_write_spec(int kind, const char *spec)
{
    char path[ALERT_PATH_MAX], tmp[ALERT_PATH_MAX + 32];
    alert_sound_file(kind, path, sizeof(path));
    mkdir(alert_state_dir(), 0755);
    if (!spec || !*spec) {
        unlink(path);
        return NV_ALERT_OK;
    }
    snprintf(tmp, sizeof(tmp), "%s.%ld.tmp", path, (long)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f) return NV_ALERT_ERR_SPAWN;
    fprintf(f, "%s\n", spec);
    fclose(f);
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return NV_ALERT_ERR_SPAWN;
    }
    return NV_ALERT_OK;
}

int nv_alert_set_sound(int kind, const char *spec)
{
    if (!alert_kind_valid(kind)) return NV_ALERT_ERR_ARG;
    if (!spec || !*spec) return alert_write_spec(kind, NULL);
    char buf[ALERT_PATH_MAX];
    snprintf(buf, sizeof(buf), "%s", spec);
    alert_trim(buf);
    if (!buf[0]) return alert_write_spec(kind, NULL);
    if (!strncmp(buf, "tone:", 5)) {
        int tone = 0;
        if (!alert_parse_int(buf + 5, &tone)) return NV_ALERT_ERR_ARG;
        tone = alert_resolve_tone(kind, tone);
        if (tone < 0) return NV_ALERT_ERR_ARG;
        char norm[32];
        snprintf(norm, sizeof(norm), "tone:%d", tone);
        return alert_write_spec(kind, norm);
    }
    if (buf[0] != '/' || !alert_audio_kind(buf)) return NV_ALERT_ERR_UNSUPPORTED;
    if (access(buf, R_OK) != 0) return NV_ALERT_ERR_ARG;
    return alert_write_spec(kind, buf);
}

int nv_alert_get_sound(int kind, char *out, size_t cap)
{
    if (!alert_kind_valid(kind) || !out || cap == 0) return NV_ALERT_ERR_ARG;
    char spec[ALERT_PATH_MAX];
    alert_read_spec(kind, spec, sizeof(spec));
    snprintf(out, cap, "%s", spec);
    return NV_ALERT_OK;
}

/* ---------------- playback engine ---------------- */

struct alert_slot {
    pid_t pid;
    int active;
    int loop;
    int marker_held;
    int audio_kind;          /* 1 WAV, 2 MP3 */
    int tone;                /* nonzero when playing a generated tone */
    char file[ALERT_PATH_MAX];
};

static struct alert_slot alert_slots[NV_ALERT_KIND_COUNT];

static void alert_slot_release_marker(struct alert_slot *s, int kind)
{
    if (!s->marker_held) return;
    s->marker_held = 0;
    nv_vol_active_release(kind == NV_ALERT_ALARM
                          ? NV_VOL_STREAM_ALARM : NV_VOL_STREAM_RING);
    nv_vol_apply_all();
}

static void alert_slot_kill(struct alert_slot *s, int kind)
{
    if (s->pid > 0) {
        pid_t p = s->pid;
        kill(-p, SIGTERM);
        kill(p, SIGTERM);
        int reaped = 0;
        for (int i = 0; i < 12; i++) {
            int st = 0;
            pid_t r = waitpid(p, &st, WNOHANG);
            if (r == p || (r < 0 && errno == ECHILD)) {
                reaped = 1;
                break;
            }
            usleep(10 * 1000);
        }
        if (!reaped) {
            kill(-p, SIGKILL);
            kill(p, SIGKILL);
            int st = 0;
            while (waitpid(p, &st, 0) < 0 && errno == EINTR) { }
        }
        s->pid = 0;
    }
    s->active = 0;
    s->loop = 0;
    alert_slot_release_marker(s, kind);
}

static int alert_spawn_child(struct alert_slot *s, int kind)
{
    const char *prog = s->audio_kind == 2 ? alert_mpg123() : alert_aplay();
    if (access(prog, X_OK) != 0) return NV_ALERT_ERR_UNAVAILABLE;
    const char *pcm = alert_pcm_name(kind);
    char *argv[9];
    int argc = 0;
    argv[argc++] = (char *)prog;
    if (s->audio_kind == 2) {
        argv[argc++] = (char *)"-q";
        argv[argc++] = (char *)"-o";
        argv[argc++] = (char *)"alsa";
        argv[argc++] = (char *)"-a";
        argv[argc++] = (char *)pcm;
    } else {
        argv[argc++] = (char *)"-q";
        argv[argc++] = (char *)"-D";
        argv[argc++] = (char *)pcm;
    }
    argv[argc++] = s->file;
    argv[argc] = NULL;

    pid_t pid = fork();
    if (pid < 0) return NV_ALERT_ERR_SPAWN;
    if (pid == 0) {
        setpgid(0, 0);
        int fd = open("/dev/null", O_RDWR);
        if (fd >= 0) {
            dup2(fd, 0);
            dup2(fd, 1);
            dup2(fd, 2);
            if (fd > 2) close(fd);
        }
        execv(argv[0], argv);
        _exit(127);
    }
    s->pid = pid;
    return NV_ALERT_OK;
}

static int alert_prepare_audio(int kind, const char *file, int tone,
                               int *audio_kind)
{
    (void)kind;
    if (tone > 0) {
        char gen[ALERT_PATH_MAX];
        int rc = alert_generate_tone(tone, gen, sizeof(gen));
        if (rc != NV_ALERT_OK) return rc;
        *audio_kind = 1;
        return NV_ALERT_OK;
    }
    int ak = alert_audio_kind(file);
    if (!ak) return NV_ALERT_ERR_UNSUPPORTED;
    if (ak == 1 && access(alert_aplay(), X_OK) != 0)
        return NV_ALERT_ERR_UNAVAILABLE;
    if (ak == 2 && access(alert_mpg123(), X_OK) != 0)
        return NV_ALERT_ERR_UNAVAILABLE;
    if (access(file, R_OK) != 0) return NV_ALERT_ERR_ARG;
    *audio_kind = ak;
    return NV_ALERT_OK;
}

static int alert_start(int kind, const char *file, int tone, int loop)
{
    if (!alert_kind_valid(kind)) return NV_ALERT_ERR_ARG;
    if (kind == NV_ALERT_RING && nv_vol_is_dnd()) return NV_ALERT_ERR_DND;

    int audio_kind = 0;
    char resolved[ALERT_PATH_MAX] = "";
    if (tone > 0) {
        int rc = alert_generate_tone(tone, resolved, sizeof(resolved));
        if (rc != NV_ALERT_OK) return rc;
        audio_kind = 1;
    } else {
        if (!file || !*file) return NV_ALERT_ERR_ARG;
        snprintf(resolved, sizeof(resolved), "%s", file);
        int rc = alert_prepare_audio(kind, resolved, 0, &audio_kind);
        if (rc != NV_ALERT_OK) return rc;
    }

    struct alert_slot *s = &alert_slots[kind];
    /* Replace any previous instance of this kind. */
    if (s->active || s->pid > 0) alert_slot_kill(s, kind);

    s->audio_kind = audio_kind;
    s->tone = tone;
    s->loop = loop ? 1 : 0;
    snprintf(s->file, sizeof(s->file), "%s", resolved);
    int rc = alert_spawn_child(s, kind);
    if (rc != NV_ALERT_OK) {
        s->pid = 0;
        s->active = 0;
        return rc;
    }
    s->active = 1;
    nv_vol_active_acquire(kind == NV_ALERT_ALARM
                          ? NV_VOL_STREAM_ALARM : NV_VOL_STREAM_RING);
    s->marker_held = 1;
    nv_vol_apply_all();
    return NV_ALERT_OK;
}

int nv_alert_play_tone(int kind, int tone, int loop)
{
    if (!alert_kind_valid(kind)) return NV_ALERT_ERR_ARG;
    int t = alert_resolve_tone(kind, tone);
    if (t < 0) return NV_ALERT_ERR_ARG;
    if (kind == NV_ALERT_RING && nv_vol_is_dnd()) return NV_ALERT_ERR_DND;
    return alert_start(kind, NULL, t, loop);
}

int nv_alert_play(int kind, const char *path, int loop)
{
    if (!alert_kind_valid(kind)) return NV_ALERT_ERR_ARG;
    if (kind == NV_ALERT_RING && nv_vol_is_dnd()) return NV_ALERT_ERR_DND;
    if (path && *path) {
        int ak = alert_audio_kind(path);
        if (!ak) return NV_ALERT_ERR_UNSUPPORTED;
        int tone = 0;
        char file[ALERT_PATH_MAX];
        snprintf(file, sizeof(file), "%s", path);
        int rc = alert_prepare_audio(kind, file, tone, &ak);
        if (rc != NV_ALERT_OK) return rc;
        return alert_start(kind, file, 0, loop);
    }
    char spec[ALERT_PATH_MAX];
    alert_read_spec(kind, spec, sizeof(spec));
    if (!strncmp(spec, "tone:", 5)) {
        int tone = 0;
        if (!alert_parse_int(spec + 5, &tone)) tone = 0;
        tone = alert_resolve_tone(kind, tone);
        if (tone < 0) tone = alert_default_tone(kind);
        return alert_start(kind, NULL, tone, loop);
    }
    if (!alert_audio_kind(spec) || access(spec, R_OK) != 0) {
        /* Saved file disappeared: fall back to the built-in default tone so
         * an alarm still rings. */
        return alert_start(kind, NULL, alert_default_tone(kind), loop);
    }
    return alert_start(kind, spec, 0, loop);
}

int nv_alert_stop(int kind)
{
    if (!alert_kind_valid(kind)) return NV_ALERT_ERR_ARG;
    struct alert_slot *s = &alert_slots[kind];
    if (s->active || s->pid > 0 || s->marker_held)
        alert_slot_kill(s, kind);
    return NV_ALERT_OK;
}

int nv_alert_stop_all(void)
{
    for (int k = 0; k < NV_ALERT_KIND_COUNT; k++)
        (void)nv_alert_stop(k);
    return NV_ALERT_OK;
}

unsigned nv_alert_active_mask(void)
{
    unsigned mask = 0;
    if (alert_slots[NV_ALERT_RING].active) mask |= NV_ALERT_ACTIVE_RING;
    if (alert_slots[NV_ALERT_ALARM].active) mask |= NV_ALERT_ACTIVE_ALARM;
    return mask;
}

int nv_alert_is_playing(int kind)
{
    if (!alert_kind_valid(kind)) return 0;
    return alert_slots[kind].active ? 1 : 0;
}

int nv_alert_tick(void)
{
    for (int k = 0; k < NV_ALERT_KIND_COUNT; k++) {
        struct alert_slot *s = &alert_slots[k];
        if (!s->active) continue;
        if (k == NV_ALERT_RING && nv_vol_is_dnd()) {
            alert_slot_kill(s, k);
            continue;
        }
        if (s->pid > 0) {
            int st = 0;
            pid_t r = waitpid(s->pid, &st, WNOHANG);
            if (r == s->pid || (r < 0 && errno == ECHILD)) {
                s->pid = 0;
                if (s->loop) {
                    if (alert_spawn_child(s, k) != NV_ALERT_OK) {
                        s->active = 0;
                        alert_slot_release_marker(s, k);
                    }
                } else {
                    s->active = 0;
                    alert_slot_release_marker(s, k);
                }
            }
        } else if (s->loop) {
            if (alert_spawn_child(s, k) != NV_ALERT_OK) {
                s->active = 0;
                alert_slot_release_marker(s, k);
            }
        } else {
            s->active = 0;
            alert_slot_release_marker(s, k);
        }
    }
    return (int)nv_alert_active_mask();
}

/* ---------------- independent volume control ---------------- */

int nv_alert_set_volume(int kind, int level)
{
    if (!alert_kind_valid(kind)) return NV_ALERT_ERR_ARG;
    int stream = kind == NV_ALERT_ALARM
               ? NV_VOL_STREAM_ALARM : NV_VOL_STREAM_RING;
    return nv_vol_set_stream_volume(stream, level, 1);
}

int nv_alert_get_volume(int kind)
{
    if (!alert_kind_valid(kind)) return NV_ALERT_ERR_ARG;
    int stream = kind == NV_ALERT_ALARM
               ? NV_VOL_STREAM_ALARM : NV_VOL_STREAM_RING;
    return nv_vol_get_level(stream);
}
