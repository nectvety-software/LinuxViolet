/* NovaLinux system media session client.
 *
 * Producers (music/video apps) open a session with the nova-media daemon and
 * publish metadata/state. Controllers (system UI) read the active session and
 * send commands back; the daemon routes them to the owning app, so the UI
 * never touches media files or another app's player.
 *
 * Wire protocol: newline-delimited ASCII on /run/nova-media.sock.
 * Producer:  HELLO PRODUCER <app>  -> OK <id>
 *            META <key> <value> | POS <ms> <utc> | STATE play|pause|stop
 *            ACTIONS <csv> | CUSTOM <id> <label> | PING | CLOSE
 *            <- CMD <verb> [arg]
 * Controller: HELLO CONTROLLER -> OK
 *            GET -> SNAP ... | NONE
 *            LIST -> SESSION ... END
 *            WATCH -> SNAP ... | NONE (and again on every change)
 *            CMD <id|active> <verb> [arg] -> OK | ERR ...
 */
#ifndef NOVA_MEDIA_H
#define NOVA_MEDIA_H

#ifndef NV_MEDIA_SOCKET
#define NV_MEDIA_SOCKET "/run/nova-media.sock"
#endif

#define NV_MEDIA_ACT_PLAY   (1u << 0)
#define NV_MEDIA_ACT_PAUSE  (1u << 1)
#define NV_MEDIA_ACT_NEXT   (1u << 2)
#define NV_MEDIA_ACT_PREV   (1u << 3)
#define NV_MEDIA_ACT_SEEK   (1u << 4)
#define NV_MEDIA_ACT_CUSTOM (1u << 5)

struct nv_media;

/* Producer. Returns NULL when the daemon is not running. */
struct nv_media *nv_media_open(const char *app);
int nv_media_meta(struct nv_media *m, const char *key, const char *value);
int nv_media_num(struct nv_media *m, const char *key, long value);
int nv_media_state(struct nv_media *m, int playing, long pos_ms, long utc);
int nv_media_actions(struct nv_media *m, unsigned actions);
int nv_media_custom(struct nv_media *m, const char *id, const char *label);
/* 1: command copied to out ("toggle", "seek 12345", "action shuffle"), 0:
 * none queued, -1: session lost. */
int nv_media_poll(struct nv_media *m, char *out, int len);
void nv_media_close(struct nv_media *m);

/* Controller (one-shot; the daemon is local, so this costs a socket round
 * trip and is safe to call from the UI thread on a button press). */
int nv_media_send_cmd(const char *session, const char *cmd);
int nv_media_get_snapshot(char *out, int len);
int nv_media_list(char *out, int len);

#endif
