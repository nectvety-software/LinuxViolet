/* qeaf_audiofy.h - Audiofy media-player model for QEAF apps.
 *
 * Audiofy (github.com/googol-apps/Audiofy) is an Android media player built on
 * Media3/ExoPlayer, Jetpack Compose and Room. None of that runtime exists in a
 * QEN module, so this library ports what is portable and honest:
 *
 *   - the media item and fixed-capacity queue (Room rows -> plain structs);
 *   - the transport state machine: play/pause/stop, next/prev, seek,
 *     repeat off/all/one, shuffle, speed 0.25x..4x, post-playback actions;
 *   - track selection (audio / video / subtitle, language and label);
 *   - player settings Audiofy exposes: resize fit/crop/fill/zoom, touch lock,
 *     equalizer preset, audio focus;
 *   - the format catalogue (audio, video, subtitle, streaming playlists).
 *
 * WHAT THIS IS NOT: there is no audio sink or decoder in QEAF ABI v9, so this
 * header makes no sound. `QEAF_AFY_HAS_AUDIO` is 0 and the model only advances
 * a clock. A future ABI with an audio service can drive the same struct.
 *
 * Header-only C11, freestanding: no libc, no allocation, no host calls.
 */
#ifndef VQEAF_QEAF_AUDIOFY_H
#define VQEAF_QEAF_AUDIOFY_H

#include <stddef.h>
#include <stdint.h>

#define QEAF_AFY_MAX_QUEUE 64
#define QEAF_AFY_MAX_TRACKS 8
#define QEAF_AFY_TITLE 96
#define QEAF_AFY_PATH 160
#define QEAF_AFY_LABEL 48
#define QEAF_AFY_LANG 12

/* ABI v9 has no audio output; keep the model from pretending otherwise. */
#define QEAF_AFY_HAS_AUDIO 0

/* ---- media kinds ------------------------------------------------------- */
#define QEAF_AFY_KIND_UNKNOWN 0u
#define QEAF_AFY_KIND_AUDIO 1u
#define QEAF_AFY_KIND_VIDEO 2u
#define QEAF_AFY_KIND_SUBTITLE 3u
#define QEAF_AFY_KIND_PLAYLIST 4u

/* ---- formats (the set Audiofy documents support for) -------------------- */
#define QEAF_AFY_FMT_UNKNOWN 0u
#define QEAF_AFY_FMT_MP3 1u
#define QEAF_AFY_FMT_AAC 2u
#define QEAF_AFY_FMT_FLAC 3u
#define QEAF_AFY_FMT_ALAC 4u
#define QEAF_AFY_FMT_WAV 5u
#define QEAF_AFY_FMT_OGG 6u
#define QEAF_AFY_FMT_OPUS 7u
#define QEAF_AFY_FMT_AMR 8u
#define QEAF_AFY_FMT_AC3 9u
#define QEAF_AFY_FMT_EAC3 10u
#define QEAF_AFY_FMT_DTS 11u
#define QEAF_AFY_FMT_TRUEHD 12u
#define QEAF_AFY_FMT_MP4 13u
#define QEAF_AFY_FMT_MKV 14u
#define QEAF_AFY_FMT_WEBM 15u
#define QEAF_AFY_FMT_TS 16u
#define QEAF_AFY_FMT_HLS 17u
#define QEAF_AFY_FMT_DASH 18u
#define QEAF_AFY_FMT_SRT 19u
#define QEAF_AFY_FMT_VTT 20u
#define QEAF_AFY_FMT_ASS 21u
#define QEAF_AFY_FMT_TTML 22u

/* ---- player state ------------------------------------------------------ */
#define QEAF_AFY_STATE_IDLE 0u
#define QEAF_AFY_STATE_BUFFERING 1u
#define QEAF_AFY_STATE_READY 2u
#define QEAF_AFY_STATE_ENDED 3u
#define QEAF_AFY_STATE_ERROR 4u

#define QEAF_AFY_REPEAT_OFF 0u
#define QEAF_AFY_REPEAT_ALL 1u
#define QEAF_AFY_REPEAT_ONE 2u

#define QEAF_AFY_RESIZE_FIT 0u
#define QEAF_AFY_RESIZE_CROP 1u
#define QEAF_AFY_RESIZE_FILL 2u
#define QEAF_AFY_RESIZE_ZOOM 3u

#define QEAF_AFY_POST_NONE 0u
#define QEAF_AFY_POST_DELETE 1u
#define QEAF_AFY_POST_NEXT 2u

#define QEAF_AFY_FOCUS_GAIN 0u
#define QEAF_AFY_FOCUS_LOSS 1u
#define QEAF_AFY_FOCUS_LOSS_TRANSIENT 2u
#define QEAF_AFY_FOCUS_DUCK 3u

#define QEAF_AFY_EQ_FLAT 0u
#define QEAF_AFY_EQ_ROCK 1u
#define QEAF_AFY_EQ_POP 2u
#define QEAF_AFY_EQ_JAZZ 3u
#define QEAF_AFY_EQ_CLASSICAL 4u
#define QEAF_AFY_EQ_BASS 5u
#define QEAF_AFY_EQ_TREBLE 6u
#define QEAF_AFY_EQ_VOCAL 7u
#define QEAF_AFY_EQ_CUSTOM 8u

#define QEAF_AFY_CONTENT_PROGRESSIVE 0u
#define QEAF_AFY_CONTENT_HLS 1u
#define QEAF_AFY_CONTENT_DASH 2u
#define QEAF_AFY_CONTENT_SMOOTH 3u

typedef struct {
    uint32_t id;
    uint8_t kind;       /* QEAF_AFY_KIND_* */
    uint8_t format;     /* QEAF_AFY_FMT_* */
    uint32_t duration_ms;
    char title[QEAF_AFY_TITLE];
    char artist[QEAF_AFY_TITLE];
    char path[QEAF_AFY_PATH];
} qeaf_afy_item_t;

typedef struct {
    uint32_t id;
    uint8_t kind;       /* audio, video or subtitle */
    uint8_t selected;
    char label[QEAF_AFY_LABEL];
    char language[QEAF_AFY_LANG];
} qeaf_afy_track_t;

typedef struct {
    qeaf_afy_item_t queue[QEAF_AFY_MAX_QUEUE];
    int32_t queue_count;
    int32_t queue_index;
    uint32_t shuffle_seed;
    uint8_t shuffle;
    uint8_t repeat;
    uint8_t state;
    uint8_t playing;
    uint8_t speed_percent;   /* 25..400, 100 = 1x */
    uint8_t resize;
    uint8_t touch_lock;
    uint8_t post_action;
    uint8_t focus;
    uint8_t eq_preset;
    uint32_t position_ms;
    uint32_t duration_ms;
    qeaf_afy_track_t tracks[QEAF_AFY_MAX_TRACKS];
    int32_t track_count;
    int32_t audio_track;
    int32_t video_track;
    int32_t subtitle_track;
    int32_t last_error;
} qeaf_afy_player_t;

/* ---- small helpers ----------------------------------------------------- */
static inline void qeaf_afy_copy(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    if(dst == NULL || cap == 0) return;
    if(src != NULL) {
        while(src[i] != '\0' && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static inline int qeaf_afy_eq_ci(const char *a, const char *b)
{
    if(a == NULL || b == NULL) return 0;
    while(*a != '\0' && *b != '\0') {
        char ca = *a, cb = *b;
        if(ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if(cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if(ca != cb) return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static inline const char *qeaf_afy_extension(const char *path)
{
    const char *dot = NULL;
    if(path == NULL) return "";
    for(const char *p = path; *p != '\0'; p++) {
        if(*p == '.') dot = p;
        else if(*p == '/' || *p == '\\') dot = NULL;
    }
    return dot == NULL ? "" : dot + 1;
}

/* ---- format catalogue -------------------------------------------------- */
static inline uint8_t qeaf_afy_format_from_path(const char *path)
{
    const char *ext = qeaf_afy_extension(path);
    if(qeaf_afy_eq_ci(ext, "mp3")) return QEAF_AFY_FMT_MP3;
    if(qeaf_afy_eq_ci(ext, "aac") || qeaf_afy_eq_ci(ext, "m4a")) return QEAF_AFY_FMT_AAC;
    if(qeaf_afy_eq_ci(ext, "flac")) return QEAF_AFY_FMT_FLAC;
    if(qeaf_afy_eq_ci(ext, "alac")) return QEAF_AFY_FMT_ALAC;
    if(qeaf_afy_eq_ci(ext, "wav")) return QEAF_AFY_FMT_WAV;
    if(qeaf_afy_eq_ci(ext, "ogg")) return QEAF_AFY_FMT_OGG;
    if(qeaf_afy_eq_ci(ext, "opus")) return QEAF_AFY_FMT_OPUS;
    if(qeaf_afy_eq_ci(ext, "amr")) return QEAF_AFY_FMT_AMR;
    if(qeaf_afy_eq_ci(ext, "ac3")) return QEAF_AFY_FMT_AC3;
    if(qeaf_afy_eq_ci(ext, "eac3")) return QEAF_AFY_FMT_EAC3;
    if(qeaf_afy_eq_ci(ext, "dts")) return QEAF_AFY_FMT_DTS;
    if(qeaf_afy_eq_ci(ext, "thd") || qeaf_afy_eq_ci(ext, "truehd")) return QEAF_AFY_FMT_TRUEHD;
    if(qeaf_afy_eq_ci(ext, "mp4") || qeaf_afy_eq_ci(ext, "m4v")) return QEAF_AFY_FMT_MP4;
    if(qeaf_afy_eq_ci(ext, "mkv")) return QEAF_AFY_FMT_MKV;
    if(qeaf_afy_eq_ci(ext, "webm")) return QEAF_AFY_FMT_WEBM;
    if(qeaf_afy_eq_ci(ext, "ts")) return QEAF_AFY_FMT_TS;
    if(qeaf_afy_eq_ci(ext, "m3u8")) return QEAF_AFY_FMT_HLS;
    if(qeaf_afy_eq_ci(ext, "mpd")) return QEAF_AFY_FMT_DASH;
    if(qeaf_afy_eq_ci(ext, "srt")) return QEAF_AFY_FMT_SRT;
    if(qeaf_afy_eq_ci(ext, "vtt")) return QEAF_AFY_FMT_VTT;
    if(qeaf_afy_eq_ci(ext, "ass") || qeaf_afy_eq_ci(ext, "ssa")) return QEAF_AFY_FMT_ASS;
    if(qeaf_afy_eq_ci(ext, "ttml")) return QEAF_AFY_FMT_TTML;
    return QEAF_AFY_FMT_UNKNOWN;
}

static inline uint8_t qeaf_afy_kind_for_format(uint8_t format)
{
    switch(format) {
    case QEAF_AFY_FMT_MP3: case QEAF_AFY_FMT_AAC: case QEAF_AFY_FMT_FLAC:
    case QEAF_AFY_FMT_ALAC: case QEAF_AFY_FMT_WAV: case QEAF_AFY_FMT_OGG:
    case QEAF_AFY_FMT_OPUS: case QEAF_AFY_FMT_AMR: case QEAF_AFY_FMT_AC3:
    case QEAF_AFY_FMT_EAC3: case QEAF_AFY_FMT_DTS: case QEAF_AFY_FMT_TRUEHD:
        return QEAF_AFY_KIND_AUDIO;
    case QEAF_AFY_FMT_MP4: case QEAF_AFY_FMT_MKV: case QEAF_AFY_FMT_WEBM:
    case QEAF_AFY_FMT_TS:
        return QEAF_AFY_KIND_VIDEO;
    case QEAF_AFY_FMT_SRT: case QEAF_AFY_FMT_VTT: case QEAF_AFY_FMT_ASS:
    case QEAF_AFY_FMT_TTML:
        return QEAF_AFY_KIND_SUBTITLE;
    case QEAF_AFY_FMT_HLS: case QEAF_AFY_FMT_DASH:
        return QEAF_AFY_KIND_PLAYLIST;
    default:
        return QEAF_AFY_KIND_UNKNOWN;
    }
}

static inline const char *qeaf_afy_format_name(uint8_t format)
{
    switch(format) {
    case QEAF_AFY_FMT_MP3: return "MP3";
    case QEAF_AFY_FMT_AAC: return "AAC";
    case QEAF_AFY_FMT_FLAC: return "FLAC";
    case QEAF_AFY_FMT_ALAC: return "ALAC";
    case QEAF_AFY_FMT_WAV: return "WAV";
    case QEAF_AFY_FMT_OGG: return "Vorbis";
    case QEAF_AFY_FMT_OPUS: return "Opus";
    case QEAF_AFY_FMT_AMR: return "AMR";
    case QEAF_AFY_FMT_AC3: return "AC-3";
    case QEAF_AFY_FMT_EAC3: return "E-AC-3";
    case QEAF_AFY_FMT_DTS: return "DTS";
    case QEAF_AFY_FMT_TRUEHD: return "TrueHD";
    case QEAF_AFY_FMT_MP4: return "MP4";
    case QEAF_AFY_FMT_MKV: return "Matroska";
    case QEAF_AFY_FMT_WEBM: return "WebM";
    case QEAF_AFY_FMT_TS: return "MPEG-TS";
    case QEAF_AFY_FMT_HLS: return "HLS";
    case QEAF_AFY_FMT_DASH: return "DASH";
    case QEAF_AFY_FMT_SRT: return "SubRip";
    case QEAF_AFY_FMT_VTT: return "WebVTT";
    case QEAF_AFY_FMT_ASS: return "ASS";
    case QEAF_AFY_FMT_TTML: return "TTML";
    default: return "unknown";
    }
}

static inline const char *qeaf_afy_kind_name(uint8_t kind)
{
    switch(kind) {
    case QEAF_AFY_KIND_AUDIO: return "audio";
    case QEAF_AFY_KIND_VIDEO: return "video";
    case QEAF_AFY_KIND_SUBTITLE: return "subtitle";
    case QEAF_AFY_KIND_PLAYLIST: return "playlist";
    default: return "unknown";
    }
}

/* ExoPlayer content type: a manifest path is adaptive, everything else is
 * progressive; .ism/.ismc is SmoothStreaming. */
static inline uint8_t qeaf_afy_content_type(const char *path)
{
    uint8_t format = qeaf_afy_format_from_path(path);
    if(format == QEAF_AFY_FMT_HLS) return QEAF_AFY_CONTENT_HLS;
    if(format == QEAF_AFY_FMT_DASH) return QEAF_AFY_CONTENT_DASH;
    const char *ext = qeaf_afy_extension(path);
    if(qeaf_afy_eq_ci(ext, "ism") || qeaf_afy_eq_ci(ext, "ismc"))
        return QEAF_AFY_CONTENT_SMOOTH;
    return QEAF_AFY_CONTENT_PROGRESSIVE;
}

/* ---- item and player setup --------------------------------------------- */
static inline void qeaf_afy_item_init(qeaf_afy_item_t *item, uint32_t id,
                                      const char *title, const char *artist,
                                      const char *path, uint32_t duration_ms)
{
    if(item == NULL) return;
    item->id = id;
    qeaf_afy_copy(item->title, sizeof(item->title), title);
    qeaf_afy_copy(item->artist, sizeof(item->artist), artist);
    qeaf_afy_copy(item->path, sizeof(item->path), path);
    item->duration_ms = duration_ms;
    item->format = qeaf_afy_format_from_path(path);
    item->kind = qeaf_afy_kind_for_format(item->format);
}

static inline void qeaf_afy_init(qeaf_afy_player_t *player)
{
    if(player == NULL) return;
    for(size_t i = 0; i < sizeof(*player); i++) ((uint8_t *)player)[i] = 0;
    player->queue_index = -1;
    player->speed_percent = 100;
    player->shuffle_seed = 0x9E3779B9u;
    player->audio_track = -1;
    player->video_track = -1;
    player->subtitle_track = -1;
}

/* ---- queue ------------------------------------------------------------- */
static inline qeaf_afy_item_t *qeaf_afy_current(qeaf_afy_player_t *player)
{
    if(player == NULL || player->queue_index < 0 ||
       player->queue_index >= player->queue_count) return NULL;
    return &player->queue[player->queue_index];
}

static inline void qeaf_afy_load_current(qeaf_afy_player_t *player)
{
    qeaf_afy_item_t *item = qeaf_afy_current(player);
    player->position_ms = 0;
    player->duration_ms = item != NULL ? item->duration_ms : 0;
    player->state = item != NULL ? QEAF_AFY_STATE_READY : QEAF_AFY_STATE_IDLE;
    player->playing = 0;
}

static inline int32_t qeaf_afy_enqueue(qeaf_afy_player_t *player,
                                       const qeaf_afy_item_t *item)
{
    if(player == NULL || item == NULL) return -1;
    if(player->queue_count >= QEAF_AFY_MAX_QUEUE) return -1;
    player->queue[player->queue_count] = *item;
    int32_t slot = player->queue_count++;
    if(player->queue_index < 0) {
        player->queue_index = slot;
        qeaf_afy_load_current(player);
    }
    return slot;
}

static inline int qeaf_afy_remove(qeaf_afy_player_t *player, int32_t index)
{
    if(player == NULL || index < 0 || index >= player->queue_count) return -1;
    uint8_t playing = player->playing;
    for(int32_t i = index; i + 1 < player->queue_count; i++)
        player->queue[i] = player->queue[i + 1];
    player->queue_count--;
    if(player->queue_count == 0) {
        player->queue_index = -1;
        player->position_ms = 0;
        player->duration_ms = 0;
        player->state = QEAF_AFY_STATE_IDLE;
        player->playing = 0;
        return 0;
    }
    if(index < player->queue_index) {
        player->queue_index--;
    } else if(index == player->queue_index) {
        if(player->queue_index >= player->queue_count)
            player->queue_index = player->queue_count - 1;
        qeaf_afy_load_current(player);
        player->playing = playing;
    }
    return 0;
}

static inline int qeaf_afy_move(qeaf_afy_player_t *player, int32_t from, int32_t to)
{
    if(player == NULL || from < 0 || from >= player->queue_count ||
       to < 0 || to >= player->queue_count) return -1;
    if(from == to) return 0;
    uint32_t current_id = player->queue[player->queue_index].id;
    qeaf_afy_item_t item = player->queue[from];
    if(from < to) {
        for(int32_t i = from; i < to; i++) player->queue[i] = player->queue[i + 1];
    } else {
        for(int32_t i = from; i > to; i--) player->queue[i] = player->queue[i - 1];
    }
    player->queue[to] = item;
    for(int32_t i = 0; i < player->queue_count; i++) {
        if(player->queue[i].id == current_id) {
            player->queue_index = i;
            break;
        }
    }
    return 0;
}

/* ---- transport --------------------------------------------------------- */
static inline uint32_t qeaf_afy_xorshift(uint32_t x)
{
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}

static inline int32_t qeaf_afy_step_index(qeaf_afy_player_t *player, int forward)
{
    if(player == NULL || player->queue_count == 0) return -1;
    if(player->shuffle && player->queue_count > 1) {
        player->shuffle_seed = qeaf_afy_xorshift(player->shuffle_seed);
        int32_t pick = (int32_t)(player->shuffle_seed % (uint32_t)player->queue_count);
        if(pick == player->queue_index)
            pick = (pick + 1) % player->queue_count;
        return pick;
    }
    int32_t next = player->queue_index + (forward ? 1 : -1);
    if(next >= player->queue_count)
        next = player->repeat == QEAF_AFY_REPEAT_ALL ? 0 : player->queue_count - 1;
    if(next < 0)
        next = player->repeat == QEAF_AFY_REPEAT_ALL ? player->queue_count - 1 : 0;
    return next;
}

static inline int32_t qeaf_afy_next(qeaf_afy_player_t *player)
{
    uint8_t playing = player != NULL ? player->playing : 0;
    int32_t index = qeaf_afy_step_index(player, 1);
    if(index < 0) return -1;
    player->queue_index = index;
    qeaf_afy_load_current(player);
    player->playing = playing;
    return index;
}

static inline int32_t qeaf_afy_prev(qeaf_afy_player_t *player)
{
    uint8_t playing = player != NULL ? player->playing : 0;
    int32_t index = qeaf_afy_step_index(player, 0);
    if(index < 0) return -1;
    player->queue_index = index;
    qeaf_afy_load_current(player);
    player->playing = playing;
    return index;
}

static inline int qeaf_afy_play(qeaf_afy_player_t *player)
{
    if(player == NULL || player->queue_index < 0) return -1;
    if(player->state == QEAF_AFY_STATE_ENDED) player->position_ms = 0;
    player->state = QEAF_AFY_STATE_READY;
    player->playing = 1;
    return 0;
}

static inline int qeaf_afy_pause(qeaf_afy_player_t *player)
{
    if(player == NULL) return -1;
    player->playing = 0;
    return 0;
}

static inline int qeaf_afy_toggle(qeaf_afy_player_t *player)
{
    if(player == NULL) return -1;
    return player->playing ? qeaf_afy_pause(player) : qeaf_afy_play(player);
}

static inline int qeaf_afy_stop(qeaf_afy_player_t *player)
{
    if(player == NULL) return -1;
    player->playing = 0;
    player->position_ms = 0;
    if(player->queue_index >= 0) player->state = QEAF_AFY_STATE_READY;
    return 0;
}

static inline uint32_t qeaf_afy_seek(qeaf_afy_player_t *player, uint32_t position_ms)
{
    if(player == NULL) return 0;
    uint32_t limit = player->duration_ms;
    if(limit > 0 && position_ms > limit) position_ms = limit;
    player->position_ms = position_ms;
    return player->position_ms;
}

/* End of the current item: post action first, then repeat, then advance. */
static inline void qeaf_afy_complete(qeaf_afy_player_t *player)
{
    if(player == NULL) return;
    if(player->post_action == QEAF_AFY_POST_DELETE) {
        if(qeaf_afy_remove(player, player->queue_index) == 0 &&
           player->queue_count > 0) player->playing = 1;
        return;
    }
    if(player->post_action == QEAF_AFY_POST_NEXT) {
        (void)qeaf_afy_next(player);
        player->playing = 1;
        return;
    }
    if(player->repeat == QEAF_AFY_REPEAT_ONE) {
        player->position_ms = 0;
        player->playing = 1;
        return;
    }
    if(player->shuffle || player->repeat == QEAF_AFY_REPEAT_ALL ||
       player->queue_index + 1 < player->queue_count) {
        (void)qeaf_afy_next(player);
        player->playing = 1;
    } else {
        player->position_ms = player->duration_ms;
        player->state = QEAF_AFY_STATE_ENDED;
        player->playing = 0;
    }
}

/* Advances the clock by wall time; speed scales media time. */
static inline uint32_t qeaf_afy_advance(qeaf_afy_player_t *player,
                                        uint32_t elapsed_ms)
{
    if(player == NULL) return 0;
    if(!player->playing || elapsed_ms == 0) return player->position_ms;
    uint64_t scaled = (uint64_t)elapsed_ms * player->speed_percent / 100u;
    player->position_ms += (uint32_t)scaled;
    if(player->duration_ms > 0 && player->position_ms >= player->duration_ms)
        qeaf_afy_complete(player);
    return player->position_ms;
}

static inline void qeaf_afy_fail(qeaf_afy_player_t *player, int32_t error)
{
    if(player == NULL) return;
    player->last_error = error;
    player->state = QEAF_AFY_STATE_ERROR;
    player->playing = 0;
}

/* ---- settings ---------------------------------------------------------- */
static inline uint8_t qeaf_afy_clamp_u8(int value, int low, int high)
{
    if(value < low) value = low;
    if(value > high) value = high;
    return (uint8_t)value;
}

static inline void qeaf_afy_set_speed(qeaf_afy_player_t *player, int percent)
{
    if(player == NULL) return;
    player->speed_percent = qeaf_afy_clamp_u8(percent, 25, 400);
}

static inline void qeaf_afy_set_repeat(qeaf_afy_player_t *player, int mode)
{
    if(player == NULL) return;
    player->repeat = qeaf_afy_clamp_u8(mode, QEAF_AFY_REPEAT_OFF,
                                       QEAF_AFY_REPEAT_ONE);
}

static inline void qeaf_afy_set_shuffle(qeaf_afy_player_t *player, int enabled)
{
    if(player == NULL) return;
    player->shuffle = enabled ? 1u : 0u;
}

static inline void qeaf_afy_set_resize(qeaf_afy_player_t *player, int mode)
{
    if(player == NULL) return;
    player->resize = qeaf_afy_clamp_u8(mode, QEAF_AFY_RESIZE_FIT,
                                       QEAF_AFY_RESIZE_ZOOM);
}

static inline void qeaf_afy_set_post_action(qeaf_afy_player_t *player, int action)
{
    if(player == NULL) return;
    player->post_action = qeaf_afy_clamp_u8(action, QEAF_AFY_POST_NONE,
                                           QEAF_AFY_POST_NEXT);
}

static inline void qeaf_afy_set_eq(qeaf_afy_player_t *player, int preset)
{
    if(player == NULL) return;
    player->eq_preset = qeaf_afy_clamp_u8(preset, QEAF_AFY_EQ_FLAT,
                                         QEAF_AFY_EQ_CUSTOM);
}

/* Audio focus: a permanent loss pauses; a duck only lowers the level, which
 * the app applies when an audio sink exists. */
static inline void qeaf_afy_set_focus(qeaf_afy_player_t *player, int focus)
{
    if(player == NULL) return;
    player->focus = qeaf_afy_clamp_u8(focus, QEAF_AFY_FOCUS_GAIN,
                                     QEAF_AFY_FOCUS_DUCK);
    if(player->focus == QEAF_AFY_FOCUS_LOSS) player->playing = 0;
}

static inline void qeaf_afy_toggle_touch_lock(qeaf_afy_player_t *player)
{
    if(player == NULL) return;
    player->touch_lock = player->touch_lock ? 0u : 1u;
}

/* ---- tracks ------------------------------------------------------------ */
static inline int32_t qeaf_afy_add_track(qeaf_afy_player_t *player, uint32_t id,
                                         int kind, const char *label,
                                         const char *language)
{
    if(player == NULL || player->track_count >= QEAF_AFY_MAX_TRACKS) return -1;
    if(kind != QEAF_AFY_KIND_AUDIO && kind != QEAF_AFY_KIND_VIDEO &&
       kind != QEAF_AFY_KIND_SUBTITLE) return -1;
    int32_t index = player->track_count++;
    qeaf_afy_track_t *track = &player->tracks[index];
    track->id = id;
    track->kind = (uint8_t)kind;
    track->selected = 0;
    qeaf_afy_copy(track->label, sizeof(track->label), label);
    qeaf_afy_copy(track->language, sizeof(track->language), language);
    return index;
}

static inline int32_t qeaf_afy_select_track(qeaf_afy_player_t *player,
                                            int32_t index)
{
    if(player == NULL || index < 0 || index >= player->track_count) return -1;
    qeaf_afy_track_t *track = &player->tracks[index];
    for(int32_t i = 0; i < player->track_count; i++)
        if(player->tracks[i].kind == track->kind) player->tracks[i].selected = 0;
    track->selected = 1;
    switch(track->kind) {
    case QEAF_AFY_KIND_AUDIO: player->audio_track = index; break;
    case QEAF_AFY_KIND_VIDEO: player->video_track = index; break;
    case QEAF_AFY_KIND_SUBTITLE: player->subtitle_track = index; break;
    default: return -1;
    }
    return index;
}

static inline void qeaf_afy_disable_subtitles(qeaf_afy_player_t *player)
{
    if(player == NULL) return;
    for(int32_t i = 0; i < player->track_count; i++)
        if(player->tracks[i].kind == QEAF_AFY_KIND_SUBTITLE)
            player->tracks[i].selected = 0;
    player->subtitle_track = -1;
}

/* ---- names for a settings / now-playing UI ----------------------------- */
static inline const char *qeaf_afy_state_name(uint8_t state)
{
    switch(state) {
    case QEAF_AFY_STATE_IDLE: return "idle";
    case QEAF_AFY_STATE_BUFFERING: return "buffering";
    case QEAF_AFY_STATE_READY: return "ready";
    case QEAF_AFY_STATE_ENDED: return "ended";
    case QEAF_AFY_STATE_ERROR: return "error";
    default: return "unknown";
    }
}

static inline const char *qeaf_afy_repeat_name(uint8_t mode)
{
    switch(mode) {
    case QEAF_AFY_REPEAT_ALL: return "all";
    case QEAF_AFY_REPEAT_ONE: return "one";
    default: return "off";
    }
}

static inline const char *qeaf_afy_resize_name(uint8_t mode)
{
    switch(mode) {
    case QEAF_AFY_RESIZE_CROP: return "crop";
    case QEAF_AFY_RESIZE_FILL: return "fill";
    case QEAF_AFY_RESIZE_ZOOM: return "zoom";
    default: return "fit";
    }
}

static inline const char *qeaf_afy_post_action_name(uint8_t action)
{
    switch(action) {
    case QEAF_AFY_POST_DELETE: return "delete";
    case QEAF_AFY_POST_NEXT: return "next";
    default: return "none";
    }
}

static inline const char *qeaf_afy_focus_name(uint8_t focus)
{
    switch(focus) {
    case QEAF_AFY_FOCUS_LOSS: return "loss";
    case QEAF_AFY_FOCUS_LOSS_TRANSIENT: return "loss-transient";
    case QEAF_AFY_FOCUS_DUCK: return "duck";
    default: return "gain";
    }
}

static inline const char *qeaf_afy_eq_name(uint8_t preset)
{
    switch(preset) {
    case QEAF_AFY_EQ_ROCK: return "Rock";
    case QEAF_AFY_EQ_POP: return "Pop";
    case QEAF_AFY_EQ_JAZZ: return "Jazz";
    case QEAF_AFY_EQ_CLASSICAL: return "Classical";
    case QEAF_AFY_EQ_BASS: return "Bass";
    case QEAF_AFY_EQ_TREBLE: return "Treble";
    case QEAF_AFY_EQ_VOCAL: return "Vocal";
    case QEAF_AFY_EQ_CUSTOM: return "Custom";
    default: return "Flat";
    }
}

#endif /* VQEAF_QEAF_AUDIOFY_H */
