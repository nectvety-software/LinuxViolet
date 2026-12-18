/* ai_voice.h - voice front-end for Nova AI: microphone capture (arecord),
 * offline speech-to-text (whisper.cpp) and text-to-speech (espeak-ng ->
 * aplay).  Routing comes from /usr/bin/nova-audio-route, which ports the
 * Redmi Note 7 Pro driver tables (TAS2563 loudspeaker on PRI_MI2S, WCD937x
 * AMIC1 capture on TX_CDC_DMA_TX_3).
 *
 * All audio work runs on a private worker thread so the chat UI keeps
 * repainting.  The UI polls ai_voice_info_get(), takes a recognized
 * utterance with ai_voice_take_text() and sends it through the agent; when
 * the reply arrives it calls ai_voice_speak().
 */
#ifndef AI_VOICE_H
#define AI_VOICE_H

#include <stdint.h>

#define AI_VOICE_TEXT_CAP 600
#define AI_VOICE_MSG_CAP  140

/* voice state shown by the UI */
enum {
	AI_VOICE_IDLE = 0,
	AI_VOICE_LISTENING,     /* arecord capturing /tmp/nova_voice.wav      */
	AI_VOICE_TRANSCRIBING,  /* whisper-cli decoding the captured wav      */
	AI_VOICE_SPEAKING,      /* espeak-ng + aplay playing the reply        */
	AI_VOICE_ERROR          /* msg holds the error; returns to idle      */
};

struct ai_voice;

struct ai_voice_info {
	int state;                      /* AI_VOICE_*                        */
	int tts_on;                     /* 1 = speak replies (Loa bật)       */
	int rec_ms;                     /* elapsed capture time, ms          */
	int rec_secs;                   /* capture cap, s                    */
	int ready;                      /* 1 = recognized text waiting       */
	char text[AI_VOICE_TEXT_CAP];   /* recognized utterance              */
	char msg[AI_VOICE_MSG_CAP];     /* status / error line (Vietnamese)  */
};

struct ai_voice *ai_voice_new(void);
void ai_voice_free(struct ai_voice *v);

/* Thread-safe snapshot for the UI. */
void ai_voice_info_get(struct ai_voice *v, struct ai_voice_info *out);

/* Queue a recording (seconds, 1..15).  Returns 0 when accepted, -1 when a
 * capture is already queued or the worker is gone. */
int  ai_voice_start_recording(struct ai_voice *v, int secs);
/* Ask the running arecord to stop now (keeps what was captured). */
void ai_voice_stop_recording(struct ai_voice *v);
/* Queue speech synthesis + playback of `text`.  Skipped when TTS is off. */
void ai_voice_speak(struct ai_voice *v, const char *text);
/* Stop the current aplay playback, if any. */
void ai_voice_stop_speaking(struct ai_voice *v);
/* Abort whatever is running (capture, whisper, playback) and reset. */
void ai_voice_cancel(struct ai_voice *v);
/* Copy the pending recognized text to `out`; returns 1 if one was waiting
 * (and clears it), 0 otherwise.  Safe to call from the UI loop. */
int  ai_voice_take_text(struct ai_voice *v, char *out, int cap);
/* Toggle and persist the speaker (TTS) switch (/opt/state/ai_tts). */
void ai_voice_set_tts(struct ai_voice *v, int on);
int  ai_voice_tts_on(struct ai_voice *v);

#endif
