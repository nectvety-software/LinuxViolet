/* Central OS audio/volume state — see nova-volume.h. */
#define _GNU_SOURCE
#include "nova-volume.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef NV_VOL_STATE_DIR
#define NV_VOL_STATE_DIR "/opt/state"
#endif
#ifndef NV_VOLUME_SET_BIN
#define NV_VOLUME_SET_BIN "/usr/bin/volume-set"
#endif

static const char *keys[NV_VOL_STREAM_COUNT] = {
    "media", "ring", "alarm", "call"
};
static const char *legacy_names[NV_VOL_STREAM_COUNT] = {
    "volume", "volume_ring", "volume_alarm", "volume_call"
};
static const char *legacy_prev_names[NV_VOL_STREAM_COUNT] = {
    "volume_prev", "volume_ring_prev", "volume_alarm_prev", "volume_call_prev"
};

static const char *state_dir(void)
{
    const char *d = getenv("NV_VOLUME_STATE_DIR");
    return (d && *d) ? d : NV_VOL_STATE_DIR;
}

static void state_path(char *buf, size_t n, const char *name)
{
    snprintf(buf, n, "%s/%s", state_dir(), name);
}

/* Parse a decimal integer without strtol/atoi/fscanf: glibc 2.38+
 * headers redirect those to __isoc23_* symbols, which do not exist when
 * the same archive object is linked into the musl-dynamic video player. */
static int parse_long(const char *p, long *out)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') p++;
    if (*p < '0' || *p > '9') return 0;
    long v = 0;
    while (*p >= '0' && *p <= '9') {
        if (v < 100000000L) v = v * 10 + (*p - '0');
        p++;
    }
    *out = neg ? -v : v;
    return 1;
}

static int parse_ulong(const char *p, unsigned long *out)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p == '+') p++;
    if (*p < '0' || *p > '9') return 0;
    unsigned long v = 0;
    while (*p >= '0' && *p <= '9') {
        if (v < 100000000UL) v = v * 10u + (unsigned long)(*p - '0');
        p++;
    }
    *out = v;
    return 1;
}

static int read_file_text(const char *path, char *buf, size_t n)
{
    if (n == 0) return -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    size_t off = 0;
    while (off + 1 < n) {
        ssize_t r = read(fd, buf + off, n - 1 - off);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (r == 0) break;
        off += (size_t)r;
    }
    close(fd);
    buf[off] = 0;
    return (int)off;
}

static int read_int_file(const char *path, int def)
{
    char b[64];
    if (read_file_text(path, b, sizeof(b)) < 0) return def;
    long v;
    if (!parse_long(b, &v)) return def;
    return (int)v;
}

int nv_vol_clamp_stream(int stream)
{
    if (stream < 0) return 0;
    if (stream >= NV_VOL_STREAM_COUNT) return NV_VOL_STREAM_COUNT - 1;
    return stream;
}

int nv_vol_clamp_level(int level)
{
    if (level < 0) return 0;
    if (level > 100) return 100;
    return level;
}

const char *nv_vol_stream_key(int stream)
{
    return keys[nv_vol_clamp_stream(stream)];
}

int nv_vol_stream_from_key(const char *key)
{
    if (!key) return -1;
    for (int i = 0; i < NV_VOL_STREAM_COUNT; i++)
        if (!strcmp(key, keys[i])) return i;
    if (!strcmp(key, "music")) return NV_VOL_STREAM_MEDIA;
    if (!strcmp(key, "notification")) return NV_VOL_STREAM_RING;
    if (!strcmp(key, "voice")) return NV_VOL_STREAM_CALL;
    return -1;
}

static int clamp_opt(int v)
{
    if (v < 0) return -1;
    if (v > 100) return 100;
    return v;
}

static void state_defaults(struct nv_vol_state *st)
{
    memset(st, 0, sizeof(*st));
    char p[512];
    state_path(p, sizeof(p), legacy_names[NV_VOL_STREAM_MEDIA]);
    int media = nv_vol_clamp_level(read_int_file(p, 50));
    st->level[NV_VOL_STREAM_MEDIA] = media;
    /* Ring / notification default 50; alarm 50; call follows the old
     * behavior where the call stream fell back to media. */
    state_path(p, sizeof(p), legacy_names[NV_VOL_STREAM_RING]);
    st->level[NV_VOL_STREAM_RING] = nv_vol_clamp_level(read_int_file(p, 50));
    state_path(p, sizeof(p), legacy_names[NV_VOL_STREAM_ALARM]);
    st->level[NV_VOL_STREAM_ALARM] = nv_vol_clamp_level(read_int_file(p, 50));
    state_path(p, sizeof(p), legacy_names[NV_VOL_STREAM_CALL]);
    st->level[NV_VOL_STREAM_CALL] = nv_vol_clamp_level(read_int_file(p, media));
    state_path(p, sizeof(p), "volume_muted");
    st->muted = read_int_file(p, 0) ? 1 : 0;
    state_path(p, sizeof(p), "dnd");
    st->dnd = read_int_file(p, 0) ? 1 : 0;
    st->selected = NV_VOL_STREAM_MEDIA;
    st->seq = 0;
    for (int i = 0; i < NV_VOL_STREAM_COUNT; i++)
        st->mute_prev[i] = -1;
    st->dnd_prev_ring = -1;
}

/* Read optional legacy prev files for old mute/DND state. */
static void state_load_legacy_prevs(struct nv_vol_state *st)
{
    char p[512];
    for (int i = 0; i < NV_VOL_STREAM_COUNT; i++) {
        state_path(p, sizeof(p), legacy_prev_names[i]);
        st->mute_prev[i] = clamp_opt(read_int_file(p, -1));
    }
    state_path(p, sizeof(p), "volume_ring_dnd_prev");
    st->dnd_prev_ring = clamp_opt(read_int_file(p, -1));
}

static int parse_state(const char *buf, struct nv_vol_state *st)
{
    int got = 0;
    const char *p = buf;
    while (*p) {
        const char *line = p;
        while (*p && *p != '\n' && *p != '\r') p++;
        const char *eol = p;
        while (*p == '\r' || *p == '\n') p++;
        while (line < eol && (*line == ' ' || *line == '\t')) line++;
        const char *eq = line;
        while (eq < eol && *eq != '=') eq++;
        if (eq >= eol) continue;
        const char *key = line;
        size_t klen = (size_t)(eq - line);
        const char *val = eq + 1;
        while (val < eol && (*val == ' ' || *val == '\t')) val++;
        char keybuf[40];
        if (klen >= sizeof(keybuf)) continue;
        memcpy(keybuf, key, klen);
        keybuf[klen] = 0;
        char valbuf[64];
        size_t vlen = (size_t)(eol - val);
        if (vlen >= sizeof(valbuf)) vlen = sizeof(valbuf) - 1;
        memcpy(valbuf, val, vlen);
        valbuf[vlen] = 0;
        long lv;
        if (!strcmp(keybuf, "seq") || !strcmp(keybuf, "revision")) {
            unsigned long uv;
            if (parse_ulong(valbuf, &uv)) {
                st->seq = uv;
                got = 1;
            }
        } else if (!strcmp(keybuf, "selected")) {
            if (parse_long(valbuf, &lv)) st->selected = nv_vol_clamp_stream((int)lv);
        } else if (!strcmp(keybuf, "muted")) {
            if (parse_long(valbuf, &lv)) st->muted = lv ? 1 : 0;
        } else if (!strcmp(keybuf, "dnd")) {
            if (parse_long(valbuf, &lv)) st->dnd = lv ? 1 : 0;
        } else if (!strcmp(keybuf, "dnd_prev_ring")) {
            if (parse_long(valbuf, &lv)) st->dnd_prev_ring = clamp_opt((int)lv);
        } else if (!strncmp(keybuf, "prev_", 5)) {
            int s = nv_vol_stream_from_key(keybuf + 5);
            if (s >= 0 && parse_long(valbuf, &lv)) st->mute_prev[s] = clamp_opt((int)lv);
        } else {
            int s = nv_vol_stream_from_key(keybuf);
            if (s >= 0 && parse_long(valbuf, &lv))
                st->level[s] = nv_vol_clamp_level((int)lv);
        }
    }
    return got;
}

static long long file_mtime_ns(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    return (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
}

/* Read the central state. Legacy files newer than the state file are
 * imported so old binaries/volume-set still writing per-stream files are
 * observed by the central state. */
int nv_vol_state_load(struct nv_vol_state *out)
{
    if (!out) return -1;
    state_defaults(out);
    char sp[512];
    state_path(sp, sizeof(sp), "volume_state");
    char buf[8192];
    int have = 0;
    if (read_file_text(sp, buf, sizeof(buf)) > 0)
        have = parse_state(buf, out);
    if (!have) {
        /* No central state yet: legacy defaults are authoritative and
         * prev files describe any in-progress mute/DND. */
        state_defaults(out);
        state_load_legacy_prevs(out);
        return 0;
    }
    /* Detect external legacy writes (old nova-ui was running before this
     * component was deployed, or /usr/bin/volume-set was called directly).
     * New commits write legacy files before state, so state is never older
     * for our own writes. */
    long long sm = file_mtime_ns(sp);
    int imported = 0;
    for (int i = 0; i < NV_VOL_STREAM_COUNT; i++) {
        char lp[512];
        state_path(lp, sizeof(lp), legacy_names[i]);
        long long lm = file_mtime_ns(lp);
        if (lm > sm) {
            int v = read_int_file(lp, out->level[i]);
            out->level[i] = nv_vol_clamp_level(v);
            imported = 1;
            sm = lm;
        }
    }
    char lp[512];
    state_path(lp, sizeof(lp), "volume_muted");
    if (file_mtime_ns(lp) > sm) {
        out->muted = read_int_file(lp, out->muted) ? 1 : 0;
        imported = 1;
        sm = file_mtime_ns(lp);
    }
    state_path(lp, sizeof(lp), "dnd");
    if (file_mtime_ns(lp) > sm) {
        out->dnd = read_int_file(lp, out->dnd) ? 1 : 0;
        imported = 1;
    }
    if (imported) out->seq++;
    return 0;
}

static int write_text_atomic(const char *path, const char *text)
{
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    size_t len = strlen(text);
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, text + off, len - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            unlink(tmp);
            return -1;
        }
        off += (size_t)w;
    }
    close(fd);
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

static void write_int_file(const char *name, int v)
{
    char path[512], text[32];
    state_path(path, sizeof(path), name);
    snprintf(text, sizeof(text), "%d\n", v);
    write_text_atomic(path, text);
}

static int state_lock(void)
{
    char p[512];
    state_path(p, sizeof(p), "volume.lock");
    int fd = open(p, O_RDWR | O_CREAT, 0666);
    if (fd < 0) return -1;
    while (flock(fd, LOCK_EX) != 0) {
        if (errno == EINTR) continue;
        close(fd);
        return -1;
    }
    return fd;
}

static void state_unlock(int fd)
{
    if (fd >= 0) {
        flock(fd, LOCK_UN);
        close(fd);
    }
}

int nv_vol_state_commit(struct nv_vol_state *st)
{
    if (!st) return -1;
    st->selected = nv_vol_clamp_stream(st->selected);
    for (int i = 0; i < NV_VOL_STREAM_COUNT; i++)
        st->level[i] = nv_vol_clamp_level(st->level[i]);
    st->muted = st->muted ? 1 : 0;
    st->dnd = st->dnd ? 1 : 0;
    st->seq++;

    mkdir(state_dir(), 0755);
    /* Mirror legacy files first so their mtimes never appear newer than the
     * central state file (the legacy import heuristic depends on it). */
    for (int i = 0; i < NV_VOL_STREAM_COUNT; i++) {
        write_int_file(legacy_names[i], st->level[i]);
        if (st->mute_prev[i] >= 0)
            write_int_file(legacy_prev_names[i], st->mute_prev[i]);
    }
    write_int_file("volume_muted", st->muted);
    write_int_file("dnd", st->dnd);
    if (st->dnd_prev_ring >= 0)
        write_int_file("volume_ring_dnd_prev", st->dnd_prev_ring);

    char text[1024];
    int n = 0;
    n += snprintf(text + n, sizeof(text) - (size_t)n, "seq=%lu\n", st->seq);
    for (int i = 0; i < NV_VOL_STREAM_COUNT; i++)
        n += snprintf(text + n, sizeof(text) - (size_t)n, "%s=%d\n",
                      keys[i], st->level[i]);
    n += snprintf(text + n, sizeof(text) - (size_t)n,
                  "selected=%d\nmuted=%d\ndnd=%d\n",
                  st->selected, st->muted, st->dnd);
    for (int i = 0; i < NV_VOL_STREAM_COUNT; i++) {
        if (st->mute_prev[i] >= 0)
            n += snprintf(text + n, sizeof(text) - (size_t)n,
                          "prev_%s=%d\n", keys[i], st->mute_prev[i]);
    }
    if (st->dnd_prev_ring >= 0)
        n += snprintf(text + n, sizeof(text) - (size_t)n,
                      "dnd_prev_ring=%d\n", st->dnd_prev_ring);
    char sp[512];
    state_path(sp, sizeof(sp), "volume_state");
    return write_text_atomic(sp, text);
}

unsigned long nv_vol_seq(void)
{
    struct nv_vol_state st;
    nv_vol_state_load(&st);
    return st.seq;
}

int nv_vol_get_level(int stream)
{
    struct nv_vol_state st;
    nv_vol_state_load(&st);
    return st.level[nv_vol_clamp_stream(stream)];
}

int nv_vol_selected(void)
{
    struct nv_vol_state st;
    nv_vol_state_load(&st);
    return nv_vol_clamp_stream(st.selected);
}

int nv_vol_is_muted(void)
{
    struct nv_vol_state st;
    nv_vol_state_load(&st);
    return st.muted;
}

int nv_vol_is_dnd(void)
{
    struct nv_vol_state st;
    nv_vol_state_load(&st);
    return st.dnd;
}

/* ------ activity markers & routing ------ */

static void marker_path(char *buf, size_t n, int stream, pid_t pid)
{
    char name[64];
    if (stream == NV_VOL_STREAM_CALL)
        snprintf(name, sizeof(name), "volume_active_%s", keys[stream]);
    else
        snprintf(name, sizeof(name), "volume_active_%s", keys[stream]);
    if (pid > 0)
        snprintf(buf, n, "%s/%s.%ld", state_dir(), name, (long)pid);
    else
        snprintf(buf, n, "%s/%s", state_dir(), name);
}

static int pid_alive(pid_t pid)
{
    if (pid <= 0) return 0;
    if (kill(pid, 0) == 0) return 1;
    return errno == EPERM;
}

int nv_vol_call_active(void)
{
    char p[512];
    state_path(p, sizeof(p), "call_active");
    if (access(p, F_OK) == 0) return 1;
    char pref[64];
    snprintf(pref, sizeof(pref), "volume_active_call.");
    DIR *d = opendir(state_dir());
    if (!d) return 0;
    struct dirent *e;
    int active = 0;
    while ((e = readdir(d))) {
        if (strncmp(e->d_name, pref, strlen(pref))) continue;
        char *end = NULL;
        long lp = 0;
        int digits = 0;
        const char *num = e->d_name + strlen(pref);
        while (*num >= '0' && *num <= '9') {
            lp = lp * 10 + (*num - '0');
            if (lp > 2000000000L) { lp = 0; break; }
            num++;
            digits = 1;
        }
        end = (char *)num;
        if (digits && *end == 0 && pid_alive((pid_t)lp)) { active = 1; break; }
    }
    closedir(d);
    return active;
}

void nv_vol_set_call_active(int active)
{
    char p[512];
    state_path(p, sizeof(p), "call_active");
    if (active) {
        mkdir(state_dir(), 0755);
        int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            char b[32];
            int n = snprintf(b, sizeof(b), "%ld\n", (long)getpid());
            if (write(fd, b, (size_t)n) != n) { /* best effort */ }
            close(fd);
        }
    } else {
        unlink(p);
    }
    nv_vol_apply_all();
}

int nv_vol_active_acquire(int stream)
{
    stream = nv_vol_clamp_stream(stream);
    mkdir(state_dir(), 0755);
    char p[512];
    marker_path(p, sizeof(p), stream, getpid());
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    char b[32];
    int n = snprintf(b, sizeof(b), "%ld\n", (long)getpid());
    if (write(fd, b, (size_t)n) != n) { /* best effort */ }
    close(fd);
    if (stream == NV_VOL_STREAM_CALL) nv_vol_set_call_active(1);
    return 0;
}

void nv_vol_active_release(int stream)
{
    stream = nv_vol_clamp_stream(stream);
    char p[512];
    marker_path(p, sizeof(p), stream, getpid());
    unlink(p);
    if (stream == NV_VOL_STREAM_CALL) {
        char cp[512];
        state_path(cp, sizeof(cp), "call_active");
        pid_t owner = (pid_t)read_int_file(cp, 0);
        if (owner == 0 || owner == getpid()) unlink(cp);
    }
}

int nv_vol_stream_active(int stream)
{
    stream = nv_vol_clamp_stream(stream);
    if (stream == NV_VOL_STREAM_CALL) return nv_vol_call_active();
    char pref[64];
    snprintf(pref, sizeof(pref), "volume_active_%s.", keys[stream]);
    size_t plen = strlen(pref);
    DIR *d = opendir(state_dir());
    if (!d) return 0;
    struct dirent *e;
    int active = 0;
    char stale[512];
    int have_stale = 0;
    while ((e = readdir(d))) {
        if (strncmp(e->d_name, pref, plen)) continue;
        const char *num = e->d_name + plen;
        char *end = NULL;
        long lp = 0;
        int digits = 0;
        while (*num >= '0' && *num <= '9') {
            lp = lp * 10 + (*num - '0');
            if (lp > 2000000000L) { lp = 0; break; }
            num++;
            digits = 1;
        }
        end = (char *)num;
        if (!digits || *end) continue;
        if (lp > 0 && pid_alive((pid_t)lp)) {
            active = 1;
            break;
        }
        if (!have_stale) {
            snprintf(stale, sizeof(stale), "%s/%s", state_dir(), e->d_name);
            have_stale = 1;
        }
    }
    closedir(d);
    if (have_stale && !active) unlink(stale);
    return active;
}

int nv_vol_route_stream(void)
{
    if (nv_vol_call_active()) return NV_VOL_STREAM_CALL;
    if (nv_vol_stream_active(NV_VOL_STREAM_ALARM)) return NV_VOL_STREAM_ALARM;
    if (nv_vol_stream_active(NV_VOL_STREAM_RING)) return NV_VOL_STREAM_RING;
    if (nv_vol_stream_active(NV_VOL_STREAM_MEDIA)) return NV_VOL_STREAM_MEDIA;
    return NV_VOL_STREAM_RING;
}

/* ------ hardware mixer apply ------ */

int nv_vol_apply(int stream, int level)
{
    stream = nv_vol_clamp_stream(stream);
    level = nv_vol_clamp_level(level);
    const char *bin = getenv("NV_VOLUME_SET_BIN");
    if (!bin || !*bin) bin = NV_VOLUME_SET_BIN;
    if (access(bin, X_OK) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        char lv[16];
        snprintf(lv, sizeof(lv), "%d", level);
        char *argv[4];
        argv[0] = (char *)bin;
        argv[1] = (char *)nv_vol_stream_key(stream);
        argv[2] = lv;
        argv[3] = NULL;
        execv(bin, argv);
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : -1;
}

/* Each stream has its own mixer control now: Media -> SoftMaster,
 * Ring -> RingMaster (dedicated PCM `ring`), Alarm -> AlarmMaster (dedicated
 * PCM `alarm`). Apply all three independently; Call is pushed only while a
 * call is live (its helper falls back to SoftMaster on this card). */
int nv_vol_apply_all(void)
{
    struct nv_vol_state st;
    nv_vol_state_load(&st);
    nv_vol_apply(NV_VOL_STREAM_MEDIA, st.level[NV_VOL_STREAM_MEDIA]);
    nv_vol_apply(NV_VOL_STREAM_RING, st.level[NV_VOL_STREAM_RING]);
    nv_vol_apply(NV_VOL_STREAM_ALARM, st.level[NV_VOL_STREAM_ALARM]);
    if (nv_vol_call_active())
        nv_vol_apply(NV_VOL_STREAM_CALL, st.level[NV_VOL_STREAM_CALL]);
    return 0;
}

/* Apply only the stream whose level changed. Call is a voice path: don't
 * run its SoftMaster fallback unless a call is actually active. */
static void vol_apply_changed(int stream, int level)
{
    if (stream == NV_VOL_STREAM_CALL) {
        if (nv_vol_call_active()) nv_vol_apply(NV_VOL_STREAM_CALL, level);
    } else {
        nv_vol_apply(stream, level);
    }
}

/* ------ atomic state mutators ------ */

/* Silence media/ring/call together. Alarm stays audible. */
static void apply_mute_locked(struct nv_vol_state *st)
{
    if (st->muted) return;
    for (int i = 0; i < NV_VOL_STREAM_COUNT; i++) {
        if (i == NV_VOL_STREAM_ALARM) continue;
        if (st->level[i] > 0) st->mute_prev[i] = st->level[i];
        st->level[i] = 0;
    }
    st->muted = 1;
}

static void clear_mute_locked(struct nv_vol_state *st)
{
    if (!st->muted) return;
    for (int i = 0; i < NV_VOL_STREAM_COUNT; i++) {
        if (i == NV_VOL_STREAM_ALARM) continue;
        if (st->level[i] == 0) {
            int p = st->mute_prev[i];
            st->level[i] = nv_vol_clamp_level(p >= 0 ? p : 50);
        }
    }
    st->muted = 0;
}

int nv_vol_set_level(int stream, int level, int apply)
{
    stream = nv_vol_clamp_stream(stream);
    level = nv_vol_clamp_level(level);
    int lock = state_lock();
    struct nv_vol_state st;
    nv_vol_state_load(&st);
    int was_muted = st.muted, was_dnd = st.dnd;
    if (st.muted && level > 0 && stream != NV_VOL_STREAM_ALARM) {
        clear_mute_locked(&st);
        /* explicit level wins over restored previous value */
    }
    if (st.dnd && stream == NV_VOL_STREAM_RING && level > 0)
        st.dnd = 0; /* explicit ring adjustment leaves DND */
    st.level[stream] = level;
    st.selected = stream;
    nv_vol_state_commit(&st);
    int final = st.level[stream];
    int all_changed = (st.muted != was_muted) || (st.dnd != was_dnd);
    state_unlock(lock);
    if (apply) {
        if (all_changed) nv_vol_apply_all();
        else vol_apply_changed(stream, final);
    }
    return final;
}

int nv_vol_adjust(int stream, int delta, int apply)
{
    stream = nv_vol_clamp_stream(stream);
    int lock = state_lock();
    struct nv_vol_state st;
    nv_vol_state_load(&st);
    int was_muted = st.muted, was_dnd = st.dnd;
    int nv = nv_vol_clamp_level(st.level[stream] + delta);
    if (st.muted && delta > 0 && stream != NV_VOL_STREAM_ALARM)
        clear_mute_locked(&st);
    if (st.dnd && stream == NV_VOL_STREAM_RING && delta > 0)
        st.dnd = 0;
    st.level[stream] = nv;
    st.selected = stream;
    nv_vol_state_commit(&st);
    int final = st.level[stream];
    int all_changed = (st.muted != was_muted) || (st.dnd != was_dnd);
    state_unlock(lock);
    if (apply) {
        if (all_changed) nv_vol_apply_all();
        else vol_apply_changed(stream, final);
    }
    return final;
}

int nv_vol_select(int stream)
{
    stream = nv_vol_clamp_stream(stream);
    int lock = state_lock();
    struct nv_vol_state st;
    nv_vol_state_load(&st);
    if (st.selected != stream) {
        st.selected = stream;
        nv_vol_state_commit(&st);
    }
    state_unlock(lock);
    return 0;
}

int nv_vol_set_stream_volume(int stream, int level, int apply)
{
    stream = nv_vol_clamp_stream(stream);
    level = nv_vol_clamp_level(level);
    int lock = state_lock();
    struct nv_vol_state st;
    nv_vol_state_load(&st);
    int actual = level;
    if (st.muted && stream != NV_VOL_STREAM_ALARM) {
        /* Keep the stream muted but remember the new level for unmute. */
        st.mute_prev[stream] = level;
        st.level[stream] = 0;
        actual = 0;
    } else if (stream == NV_VOL_STREAM_RING && st.dnd) {
        /* DND stays active; remember the preset for when it is lifted. */
        st.dnd_prev_ring = level;
        st.level[NV_VOL_STREAM_RING] = 0;
        actual = 0;
    } else {
        st.level[stream] = level;
    }
    nv_vol_state_commit(&st);
    state_unlock(lock);
    if (apply) vol_apply_changed(stream, actual);
    return actual;
}

int nv_vol_set_muted(int muted, int apply)
{
    muted = muted ? 1 : 0;
    int lock = state_lock();
    struct nv_vol_state st;
    nv_vol_state_load(&st);
    if (muted) apply_mute_locked(&st);
    else clear_mute_locked(&st);
    nv_vol_state_commit(&st);
    int m = st.muted;
    int media = st.level[NV_VOL_STREAM_MEDIA];
    int call = st.level[NV_VOL_STREAM_CALL];
    state_unlock(lock);
    (void)media; (void)call;
    if (apply) nv_vol_apply_all();
    return m;
}

int nv_vol_set_dnd(int dnd, int apply)
{
    dnd = dnd ? 1 : 0;
    int lock = state_lock();
    struct nv_vol_state st;
    nv_vol_state_load(&st);
    if (dnd) {
        if (!st.dnd) {
            if (st.level[NV_VOL_STREAM_RING] > 0)
                st.dnd_prev_ring = st.level[NV_VOL_STREAM_RING];
            st.level[NV_VOL_STREAM_RING] = 0;
            st.dnd = 1;
        }
    } else if (st.dnd) {
        int p = st.dnd_prev_ring >= 0 ? st.dnd_prev_ring : 50;
        st.level[NV_VOL_STREAM_RING] = nv_vol_clamp_level(p);
        st.dnd = 0;
    }
    nv_vol_state_commit(&st);
    int flag = st.dnd;
    int ring = st.level[NV_VOL_STREAM_RING];
    state_unlock(lock);
    (void)ring;
    if (apply) nv_vol_apply_all();
    return flag;
}
