/* Media player model for the QEAF native API.
 *
 * Header-only C11 port of the Rust `plyr.rs` source in the same .vqe package,
 * itself a port of Plyrio (<https://github.com/zainulhassan815/plyrio>,
 * GPL-3.0), an App Inventor extension embedding Plyr.io in a WebView.
 *
 * Kept from the original: media types, the twelve UI controls, subtitle
 * tracks, quality selection (1-based), transport commands, seek truncation to
 * seconds, speed, loop, visibility toggles, the event set and the
 * milliseconds -> hh:mm:ss formatter.
 *
 * Replaced: the WebView/Plyr.js player, the JS bridge and Android fullscreen
 * chrome. Decoding/rendering is the app's job (for example with the QEAF media
 * library); this is the state machine between input and a media sink.
 */
#ifndef VQEAF_QEAF_PLYR_H
#define VQEAF_QEAF_PLYR_H

#include <stdint.h>
#include <stddef.h>

#define QEAF_PLYR_MAX_TRACKS 8
#define QEAF_PLYR_MAX_QUALITIES 8
#define QEAF_PLYR_MAX_EVENTS 24
#define QEAF_PLYR_MAX_TEXT 96

typedef struct {
    char bytes[QEAF_PLYR_MAX_TEXT];
    uint8_t len;
} qeaf_plyr_text_t;

typedef enum {
    QEAF_PLYR_MEDIA_VIDEO = 0,
    QEAF_PLYR_MEDIA_AUDIO,
    QEAF_PLYR_MEDIA_HLS,
    QEAF_PLYR_MEDIA_VIMEO,
    QEAF_PLYR_MEDIA_YOUTUBE,
    QEAF_PLYR_MEDIA_COUNT
} qeaf_plyr_media_type_t;

typedef enum {
    QEAF_PLYR_CONTROL_PLAY_LARGE = 0,
    QEAF_PLYR_CONTROL_PLAY,
    QEAF_PLYR_CONTROL_REWIND,
    QEAF_PLYR_CONTROL_FORWARD,
    QEAF_PLYR_CONTROL_PROGRESS,
    QEAF_PLYR_CONTROL_CURRENT_TIME,
    QEAF_PLYR_CONTROL_DURATION,
    QEAF_PLYR_CONTROL_MUTE,
    QEAF_PLYR_CONTROL_VOLUME,
    QEAF_PLYR_CONTROL_CAPTIONS,
    QEAF_PLYR_CONTROL_SETTINGS,
    QEAF_PLYR_CONTROL_FULLSCREEN,
    QEAF_PLYR_CONTROL_COUNT
} qeaf_plyr_control_t;

#define QEAF_PLYR_ALL_CONTROLS 0x0FFFu

typedef enum {
    QEAF_PLYR_STATE_IDLE = 0,
    QEAF_PLYR_STATE_LOADING,
    QEAF_PLYR_STATE_READY,
    QEAF_PLYR_STATE_PLAYING,
    QEAF_PLYR_STATE_PAUSED,
    QEAF_PLYR_STATE_ENDED,
    QEAF_PLYR_STATE_ERROR
} qeaf_plyr_state_t;

typedef enum {
    QEAF_PLYR_EVENT_ERROR = 0,
    QEAF_PLYR_EVENT_READY,
    QEAF_PLYR_EVENT_PLAY,
    QEAF_PLYR_EVENT_PAUSE,
    QEAF_PLYR_EVENT_COMPLETE,
    QEAF_PLYR_EVENT_FULLSCREEN_CHANGED,
    QEAF_PLYR_EVENT_GOT_METADATA,
    QEAF_PLYR_EVENT_TIME_UPDATED,
    QEAF_PLYR_EVENT_GOT_TEXT,
    QEAF_PLYR_EVENT_TRACK_ADDED,
    QEAF_PLYR_EVENT_LOADING_STATE
} qeaf_plyr_event_kind_t;

typedef enum {
    QEAF_PLYR_OK = 0,
    QEAF_PLYR_ERR_EMPTY_MEDIA_TYPE = 1,
    QEAF_PLYR_ERR_EMPTY_PATH,
    QEAF_PLYR_ERR_INVALID_QUALITY,
    QEAF_PLYR_ERR_INVALID_TRACK,
    QEAF_PLYR_ERR_NO_SPACE,
    QEAF_PLYR_ERR_NOT_INITIALIZED
} qeaf_plyr_error_t;

typedef struct {
    qeaf_plyr_text_t path;
    qeaf_plyr_text_t language;
    qeaf_plyr_text_t label;
} qeaf_plyr_track_t;

typedef struct {
    uint8_t kind;
    qeaf_plyr_text_t text;   /* Error message, time, caption, language */
    qeaf_plyr_text_t text2;  /* Track path */
    uint8_t flag;            /* fullscreen / loading */
    /* GotMetadata snapshot */
    uint8_t media_type;
    int16_t quality;
    uint8_t track_count;
    uint32_t position_ms;
    uint32_t duration_ms;
} qeaf_plyr_event_t;

typedef struct {
    qeaf_plyr_text_t source;
    qeaf_plyr_text_t poster;
    qeaf_plyr_text_t subtitle;
    qeaf_plyr_text_t subtitle_language;
    qeaf_plyr_text_t subtitle_label;
    uint8_t media_type;
    uint16_t controls;
    qeaf_plyr_track_t tracks[QEAF_PLYR_MAX_TRACKS];
    uint8_t track_count;
    int16_t current_track;
    qeaf_plyr_text_t qualities[QEAF_PLYR_MAX_QUALITIES];
    uint8_t quality_count;
    int16_t current_quality;
    uint8_t state;
    uint32_t position_ms;
    uint32_t duration_ms;
    uint8_t volume;
    uint8_t muted;
    int32_t speed_milli;
    uint8_t looping;
    uint8_t controls_visible;
    uint8_t captions_visible;
    uint8_t fullscreen;
    uint8_t initialized;
    qeaf_plyr_event_t events[QEAF_PLYR_MAX_EVENTS];
    uint8_t event_head;
    uint8_t event_tail;
} qeaf_plyr_t;

static inline size_t qeaf_plyr_strlen(const char *text)
{
    size_t length = 0;
    if(text == NULL) return 0;
    while(text[length] != '\0') length++;
    return length;
}

static inline int qeaf_plyr_streq_ci(const char *a, const char *b)
{
    while(*a != '\0' && *b != '\0') {
        char ca = *a, cb = *b;
        if(ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if(cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if(ca != cb) return 0;
        a++;
        b++;
    }
    return *a == *b;
}

static inline qeaf_plyr_text_t qeaf_plyr_text(const char *value)
{
    qeaf_plyr_text_t text;
    size_t length = value != NULL ? qeaf_plyr_strlen(value) : 0;
    size_t i;
    text.len = 0;
    if(value == NULL) return text;
    if(length > QEAF_PLYR_MAX_TEXT - 1) length = QEAF_PLYR_MAX_TEXT - 1;
    for(i = 0; i < length; i++) text.bytes[i] = value[i];
    text.bytes[length] = '\0';
    text.len = (uint8_t)length;
    return text;
}

static inline const char *qeaf_plyr_text_str(const qeaf_plyr_text_t *text)
{
    return text->bytes;
}

/* First two characters of a language tag ("pt-BR" -> "pt"). */
static inline qeaf_plyr_text_t qeaf_plyr_label(const char *language)
{
    char buffer[3];
    size_t length = qeaf_plyr_strlen(language);
    if(length > 2) length = 2;
    for(size_t i = 0; i < length; i++) buffer[i] = language[i];
    buffer[length] = '\0';
    return qeaf_plyr_text(buffer);
}

static inline const char *qeaf_plyr_media_type_name(uint8_t kind)
{
    switch(kind) {
    case QEAF_PLYR_MEDIA_AUDIO: return "audio";
    case QEAF_PLYR_MEDIA_HLS: return "hls";
    case QEAF_PLYR_MEDIA_VIMEO: return "vimeo";
    case QEAF_PLYR_MEDIA_YOUTUBE: return "youtube";
    default: return "video";
    }
}

/* Returns QEAF_PLYR_MEDIA_COUNT when unknown. */
static inline uint8_t qeaf_plyr_media_type_from_name(const char *name)
{
    uint8_t i;
    for(i = 0; i < QEAF_PLYR_MEDIA_COUNT; i++)
        if(qeaf_plyr_streq_ci(name, qeaf_plyr_media_type_name(i))) return i;
    return QEAF_PLYR_MEDIA_COUNT;
}

static inline const char *qeaf_plyr_control_name(uint8_t control)
{
    switch(control) {
    case QEAF_PLYR_CONTROL_PLAY_LARGE: return "play-large";
    case QEAF_PLYR_CONTROL_PLAY: return "play";
    case QEAF_PLYR_CONTROL_REWIND: return "rewind";
    case QEAF_PLYR_CONTROL_FORWARD: return "fast-forward";
    case QEAF_PLYR_CONTROL_PROGRESS: return "progress";
    case QEAF_PLYR_CONTROL_CURRENT_TIME: return "current-time";
    case QEAF_PLYR_CONTROL_DURATION: return "duration";
    case QEAF_PLYR_CONTROL_MUTE: return "mute";
    case QEAF_PLYR_CONTROL_VOLUME: return "volume";
    case QEAF_PLYR_CONTROL_CAPTIONS: return "captions";
    case QEAF_PLYR_CONTROL_SETTINGS: return "settings";
    case QEAF_PLYR_CONTROL_FULLSCREEN: return "fullscreen";
    default: return "";
    }
}

static inline uint16_t qeaf_plyr_control_bit(uint8_t control)
{
    return control < QEAF_PLYR_CONTROL_COUNT ? (uint16_t)(1u << control) : 0;
}

static inline qeaf_plyr_text_t qeaf_plyr_format(uint32_t milliseconds)
{
    uint32_t seconds = milliseconds / 1000u;
    uint32_t hours = seconds / 3600u;
    uint32_t minutes = (seconds % 3600u) / 60u;
    uint32_t secs = seconds % 60u;
    char buffer[9];
    buffer[0] = (char)('0' + hours / 10u % 10u);
    buffer[1] = (char)('0' + hours % 10u);
    buffer[2] = ':';
    buffer[3] = (char)('0' + minutes / 10u);
    buffer[4] = (char)('0' + minutes % 10u);
    buffer[5] = ':';
    buffer[6] = (char)('0' + secs / 10u);
    buffer[7] = (char)('0' + secs % 10u);
    buffer[8] = '\0';
    return qeaf_plyr_text(buffer);
}

static inline void qeaf_plyr_init(qeaf_plyr_t *player)
{
    uint8_t i;
    player->source = qeaf_plyr_text("");
    player->poster = qeaf_plyr_text("");
    player->subtitle = qeaf_plyr_text("");
    player->subtitle_language = qeaf_plyr_text("");
    player->subtitle_label = qeaf_plyr_text("");
    player->media_type = QEAF_PLYR_MEDIA_VIDEO;
    player->controls = QEAF_PLYR_ALL_CONTROLS;
    for(i = 0; i < QEAF_PLYR_MAX_TRACKS; i++) {
        player->tracks[i].path = qeaf_plyr_text("");
        player->tracks[i].language = qeaf_plyr_text("");
        player->tracks[i].label = qeaf_plyr_text("");
    }
    player->track_count = 0;
    player->current_track = -1;
    for(i = 0; i < QEAF_PLYR_MAX_QUALITIES; i++) player->qualities[i] = qeaf_plyr_text("");
    player->quality_count = 0;
    player->current_quality = -1;
    player->state = QEAF_PLYR_STATE_IDLE;
    player->position_ms = 0;
    player->duration_ms = 0;
    player->volume = 100;
    player->muted = 0;
    player->speed_milli = 1000;
    player->looping = 0;
    player->controls_visible = 1;
    player->captions_visible = 0;
    player->fullscreen = 0;
    player->initialized = 0;
    for(i = 0; i < QEAF_PLYR_MAX_EVENTS; i++) player->events[i].kind = 0xFF;
    player->event_head = 0;
    player->event_tail = 0;
}

static inline void qeaf_plyr_push(qeaf_plyr_t *player, qeaf_plyr_event_t event)
{
    uint8_t next = (uint8_t)((player->event_head + 1) % QEAF_PLYR_MAX_EVENTS);
    if(next == player->event_tail)
        player->event_tail = (uint8_t)((player->event_tail + 1) % QEAF_PLYR_MAX_EVENTS);
    player->events[player->event_head] = event;
    player->event_head = next;
}

static inline int qeaf_plyr_next_event(qeaf_plyr_t *player, qeaf_plyr_event_t *out)
{
    if(player->event_tail == player->event_head) return 0;
    *out = player->events[player->event_tail];
    player->event_tail = (uint8_t)((player->event_tail + 1) % QEAF_PLYR_MAX_EVENTS);
    return 1;
}

static inline qeaf_plyr_event_t qeaf_plyr_make_event(uint8_t kind)
{
    qeaf_plyr_event_t event;
    event.kind = kind;
    event.text = qeaf_plyr_text("");
    event.text2 = qeaf_plyr_text("");
    event.flag = 0;
    event.media_type = 0;
    event.quality = 0;
    event.track_count = 0;
    event.position_ms = 0;
    event.duration_ms = 0;
    return event;
}

static inline void qeaf_plyr_error(qeaf_plyr_t *player, const char *message)
{
    qeaf_plyr_event_t event = qeaf_plyr_make_event(QEAF_PLYR_EVENT_ERROR);
    event.text = qeaf_plyr_text(message);
    qeaf_plyr_push(player, event);
}

/* Initialize(path, thumbnail, subtitle, subtitlesLang, mediaType, controls). */
static inline int qeaf_plyr_initialize(qeaf_plyr_t *player, const char *path,
                                       const char *thumbnail, const char *subtitle,
                                       const char *subtitle_language,
                                       const char *media_type, uint16_t controls)
{
    uint8_t kind = qeaf_plyr_media_type_from_name(media_type);
    if(kind == QEAF_PLYR_MEDIA_COUNT) return QEAF_PLYR_ERR_EMPTY_MEDIA_TYPE;
    if(path == NULL || path[0] == '\0') {
        qeaf_plyr_error(player, "Path can't be empty");
        return QEAF_PLYR_ERR_EMPTY_PATH;
    }
    player->source = qeaf_plyr_text(path);
    player->poster = qeaf_plyr_text(thumbnail);
    player->media_type = kind;
    player->controls = (uint16_t)(controls & QEAF_PLYR_ALL_CONTROLS);
    if(subtitle != NULL && subtitle[0] != '\0') {
        player->subtitle = qeaf_plyr_text(subtitle);
        player->subtitle_language = qeaf_plyr_text(subtitle_language);
        player->subtitle_label = qeaf_plyr_label(subtitle_language);
    }
    player->initialized = 1;
    player->state = QEAF_PLYR_STATE_LOADING;
    {
        qeaf_plyr_event_t event = qeaf_plyr_make_event(QEAF_PLYR_EVENT_LOADING_STATE);
        event.flag = 1;
        qeaf_plyr_push(player, event);
    }
    return QEAF_PLYR_OK;
}

/* The player page finished loading (the original init(...) call). */
static inline void qeaf_plyr_ready(qeaf_plyr_t *player)
{
    qeaf_plyr_event_t event;
    if(!player->initialized) return;
    player->state = QEAF_PLYR_STATE_READY;
    event = qeaf_plyr_make_event(QEAF_PLYR_EVENT_LOADING_STATE);
    event.flag = 0;
    qeaf_plyr_push(player, event);
    qeaf_plyr_push(player, qeaf_plyr_make_event(QEAF_PLYR_EVENT_READY));
}

static inline void qeaf_plyr_play(qeaf_plyr_t *player)
{
    if(!player->initialized) return;
    player->state = QEAF_PLYR_STATE_PLAYING;
    qeaf_plyr_push(player, qeaf_plyr_make_event(QEAF_PLYR_EVENT_PLAY));
}

static inline void qeaf_plyr_pause(qeaf_plyr_t *player)
{
    if(player->state != QEAF_PLYR_STATE_PLAYING) return;
    player->state = QEAF_PLYR_STATE_PAUSED;
    qeaf_plyr_push(player, qeaf_plyr_make_event(QEAF_PLYR_EVENT_PAUSE));
}

static inline void qeaf_plyr_stop(qeaf_plyr_t *player)
{
    qeaf_plyr_event_t event = qeaf_plyr_make_event(QEAF_PLYR_EVENT_TIME_UPDATED);
    player->state = QEAF_PLYR_STATE_READY;
    player->position_ms = 0;
    qeaf_plyr_push(player, qeaf_plyr_make_event(QEAF_PLYR_EVENT_PAUSE));
    event.text = qeaf_plyr_format(0);
    qeaf_plyr_push(player, event);
}

static inline void qeaf_plyr_set_loop(qeaf_plyr_t *player, int looping)
{
    player->looping = looping ? 1 : 0;
}

static inline int qeaf_plyr_set_source(qeaf_plyr_t *player, const char *source)
{
    if(source == NULL || source[0] == '\0') {
        qeaf_plyr_error(player, "Path can't be empty");
        return QEAF_PLYR_ERR_EMPTY_PATH;
    }
    player->source = qeaf_plyr_text(source);
    player->position_ms = 0;
    return QEAF_PLYR_OK;
}

static inline void qeaf_plyr_set_thumbnail(qeaf_plyr_t *player, const char *poster)
{
    player->poster = qeaf_plyr_text(poster);
}

static inline int qeaf_plyr_add_subtitle(qeaf_plyr_t *player, const char *path,
                                         const char *language)
{
    qeaf_plyr_event_t event;
    if(path == NULL || path[0] == '\0') {
        qeaf_plyr_error(player, "Path can't be empty");
        return QEAF_PLYR_ERR_EMPTY_PATH;
    }
    if(player->track_count >= QEAF_PLYR_MAX_TRACKS) {
        qeaf_plyr_error(player, "No space for more subtitle tracks");
        return QEAF_PLYR_ERR_NO_SPACE;
    }
    player->tracks[player->track_count].path = qeaf_plyr_text(path);
    player->tracks[player->track_count].language = qeaf_plyr_text(language);
    player->tracks[player->track_count].label = qeaf_plyr_label(language);
    player->track_count++;
    player->current_track = (int16_t)(player->track_count - 1);
    event = qeaf_plyr_make_event(QEAF_PLYR_EVENT_TRACK_ADDED);
    event.text = qeaf_plyr_text(language);
    event.text2 = qeaf_plyr_text(path);
    qeaf_plyr_push(player, event);
    return QEAF_PLYR_OK;
}

static inline void qeaf_plyr_remove_subtitles(qeaf_plyr_t *player)
{
    player->track_count = 0;
    player->current_track = -1;
    player->captions_visible = 0;
}

/* CurrentTrack property (1-based, 0 disables captions). */
static inline int qeaf_plyr_set_current_track(qeaf_plyr_t *player, int32_t index)
{
    if(index == 0) {
        player->current_track = -1;
        return QEAF_PLYR_OK;
    }
    if(index < 1 || index > player->track_count) {
        qeaf_plyr_error(player, "Invalid subtitle track index");
        return QEAF_PLYR_ERR_INVALID_TRACK;
    }
    player->current_track = (int16_t)(index - 1);
    return QEAF_PLYR_OK;
}

/* SeekTo(milliseconds): the original truncates to whole seconds. */
static inline void qeaf_plyr_seek_to(qeaf_plyr_t *player, uint32_t milliseconds)
{
    qeaf_plyr_event_t event = qeaf_plyr_make_event(QEAF_PLYR_EVENT_TIME_UPDATED);
    player->position_ms = (milliseconds / 1000u) * 1000u;
    if(player->duration_ms > 0 && player->position_ms > player->duration_ms)
        player->position_ms = player->duration_ms;
    event.text = qeaf_plyr_format(player->position_ms);
    qeaf_plyr_push(player, event);
}

static inline void qeaf_plyr_forward(qeaf_plyr_t *player, uint32_t milliseconds)
{
    uint32_t step = (milliseconds / 1000u) * 1000u;
    uint32_t target = player->position_ms + step;
    if(target < player->position_ms) target = 0xFFFFFFFFu;
    qeaf_plyr_seek_to(player, target);
}

static inline void qeaf_plyr_rewind(qeaf_plyr_t *player, uint32_t milliseconds)
{
    qeaf_plyr_event_t event = qeaf_plyr_make_event(QEAF_PLYR_EVENT_TIME_UPDATED);
    uint32_t step = (milliseconds / 1000u) * 1000u;
    player->position_ms = player->position_ms > step ? player->position_ms - step : 0;
    event.text = qeaf_plyr_format(player->position_ms);
    qeaf_plyr_push(player, event);
}

static inline int qeaf_plyr_add_quality(qeaf_plyr_t *player, const char *label)
{
    if(player->quality_count >= QEAF_PLYR_MAX_QUALITIES) return QEAF_PLYR_ERR_NO_SPACE;
    player->qualities[player->quality_count] = qeaf_plyr_text(label);
    player->quality_count++;
    if(player->current_quality < 0) player->current_quality = 0;
    return QEAF_PLYR_OK;
}

/* CurrentQuality property (1-based, like the original's --index). */
static inline int qeaf_plyr_set_quality(qeaf_plyr_t *player, int32_t index)
{
    if(index < 1 || index > player->quality_count) {
        qeaf_plyr_error(player, "Invalid quality index");
        return QEAF_PLYR_ERR_INVALID_QUALITY;
    }
    player->current_quality = (int16_t)(index - 1);
    return QEAF_PLYR_OK;
}

/* Speed property in thousandths (1000 = 1x). */
static inline void qeaf_plyr_set_speed_milli(qeaf_plyr_t *player, int32_t speed_milli)
{
    if(speed_milli > 0) player->speed_milli = speed_milli;
}

static inline void qeaf_plyr_set_controls_visible(qeaf_plyr_t *player, int visible)
{
    player->controls_visible = visible ? 1 : 0;
}

static inline void qeaf_plyr_set_captions_visible(qeaf_plyr_t *player, int visible)
{
    player->captions_visible = visible ? 1 : 0;
}

/* GetMetadata: emits the current metadata snapshot. */
static inline void qeaf_plyr_get_metadata(qeaf_plyr_t *player)
{
    qeaf_plyr_event_t event = qeaf_plyr_make_event(QEAF_PLYR_EVENT_GOT_METADATA);
    event.text = player->source;
    event.media_type = player->media_type;
    event.quality = player->current_quality;
    event.track_count = player->track_count;
    event.position_ms = player->position_ms;
    event.duration_ms = player->duration_ms;
    qeaf_plyr_push(player, event);
}

static inline void qeaf_plyr_set_duration(qeaf_plyr_t *player, uint32_t milliseconds)
{
    player->duration_ms = milliseconds;
}

static inline void qeaf_plyr_update_position(qeaf_plyr_t *player, uint32_t milliseconds)
{
    qeaf_plyr_event_t event = qeaf_plyr_make_event(QEAF_PLYR_EVENT_TIME_UPDATED);
    player->position_ms = milliseconds;
    event.text = qeaf_plyr_format(milliseconds);
    qeaf_plyr_push(player, event);
}

static inline void qeaf_plyr_ended(qeaf_plyr_t *player)
{
    qeaf_plyr_event_t event;
    if(player->looping) {
        player->position_ms = 0;
        event = qeaf_plyr_make_event(QEAF_PLYR_EVENT_TIME_UPDATED);
        event.text = qeaf_plyr_format(0);
        qeaf_plyr_push(player, event);
        qeaf_plyr_push(player, qeaf_plyr_make_event(QEAF_PLYR_EVENT_PLAY));
    } else {
        player->state = QEAF_PLYR_STATE_ENDED;
        qeaf_plyr_push(player, qeaf_plyr_make_event(QEAF_PLYR_EVENT_COMPLETE));
    }
}

static inline void qeaf_plyr_caption_text(qeaf_plyr_t *player, const char *text)
{
    qeaf_plyr_event_t event = qeaf_plyr_make_event(QEAF_PLYR_EVENT_GOT_TEXT);
    event.text = qeaf_plyr_text(text);
    qeaf_plyr_push(player, event);
}

static inline void qeaf_plyr_set_fullscreen(qeaf_plyr_t *player, int fullscreen)
{
    qeaf_plyr_event_t event = qeaf_plyr_make_event(QEAF_PLYR_EVENT_FULLSCREEN_CHANGED);
    player->fullscreen = fullscreen ? 1 : 0;
    event.flag = player->fullscreen;
    qeaf_plyr_push(player, event);
}

static inline void qeaf_plyr_fail(qeaf_plyr_t *player, const char *message)
{
    player->state = QEAF_PLYR_STATE_ERROR;
    qeaf_plyr_error(player, message);
}

static inline int qeaf_plyr_controls_contains(const qeaf_plyr_t *player, uint8_t control)
{
    return (player->controls & qeaf_plyr_control_bit(control)) != 0;
}

#endif /* VQEAF_QEAF_PLYR_H */
