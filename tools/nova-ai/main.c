/* nova-ai - Nova AI chatbox for NovaLinux.
 *
 * Local assistant UI on top of ai_agent.c: a chat thread with the bundled
 * GGUF model (llama-server on 127.0.0.1:8080) and an agent that talks to
 * the OS and devices through the nova-mcp server (battery, Wi-Fi,
 * Bluetooth, USB, IoT, files, settings, shell).  Device requests are
 * routed locally (ai_intent.c) so they answer instantly; free-form
 * questions go to the local model.  Dangerous tools (exec, write_file)
 * pause on a confirm sheet.
 *
 * Layout: status bar + app bar (agent toggle, clear), scrolling message
 * bubbles (user / assistant / tool cards), input bar with the shared
 * Telex keyboard, and a confirm sheet above the bar.
 */
#define _GNU_SOURCE

#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "nova-ui.h"
#include "nova-status.h"
#include "nova-kb.h"
#include "nova-kb-voice.h"
#include "nova-clipboard.h"
#include "nova-clip-history.h"
#include "nova-copypaste.h"

#include "ai_agent.h"
#include "ai_tools.h"
#include "ai_voice.h"

#define KB_VI_PATH  "/opt/state/kb_vi"
#define AGENT_PATH  "/opt/state/ai_agent"
#define DBG_DIR     "/opt/state/debug"
#define VOICE_REC_SECS 5

#define SNAP_TEXT   4096
#define BUB_MAX_LINES 256

static int ui_u, margin, sbh, gbot;
static int dp(int v) { return v * ui_u; }
static int W(void) { return nv_fb()->w; }
static int H(void) { return nv_fb()->h; }

static long long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static struct ai_agent *A;
static struct ai_voice *V;
static struct ai_voice_info VI;
static int voice_reply_pending;     /* speak the reply of this turn */
static int running = 1;

/* ---------- input / keyboard state ---------- */

static char input[512];
static int input_len;
static int kb_open, kb_page, kb_shift, kb_vi;
static int kb_clip_open, kb_clip_offset;
static struct kb_geo kb_g;
static struct kb_telex tl;
static char kb_voice_status[180];
static int kb_voice_last = -1;
/* Shared copy/paste selection state for the message input bar. */
static struct nv_cp_sel ai_sel;
static struct nv_cp_toolbar ai_cp_tb;
static struct nv_cliph ai_cliph;
static int ai_cp_mode;

/* scroll state: scroll_up = px scrolled up from the newest message */
static int scroll_up;
static int follow_bottom = 1;
static int g_total_h, g_view_h;     /* computed in draw */
static int drag_last = -1;

static void save_kb_vi(void)
{
	FILE *f = fopen(KB_VI_PATH, "w");
	if (!f)
		return;
	fprintf(f, "%d\n", kb_vi);
	fclose(f);
}

static int line_h(int s)
{
	if (s <= 2)
		return dp(15);
	if (s == 3)
		return dp(22);
	if (s == 4)
		return dp(28);
	return dp(16 * s);
}

/* vertically centred text in a raw-pixel band (same trick as weather) */
static void tcenter(int cx, int band_y, int band_h, int s, uint32_t rgb,
		    const char *t)
{
	int y = band_y + (band_h - 16 * s) / 2;
	nv_text(cx - nv_textw(s, t) / 2, y, s, rgb, t);
}

static void tleft(int x, int band_y, int band_h, int s, uint32_t rgb,
		  const char *t)
{
	nv_text(x, band_y + (band_h - 16 * s) / 2, s, rgb, t);
}

static void trunc_to(char *buf, int bufsz, int s, int maxw, const char *src)
{
	snprintf(buf, bufsz, "%s", src);
	while (buf[0] && nv_textw(s, buf) > maxw) {
		int n = (int)strlen(buf);
		while (n > 0 && ((unsigned char)buf[n - 1] & 0xC0) == 0x80)
			n--;
		if (n > 0)
			n--;
		buf[n] = 0;
		if (n <= 3)
			break;
	}
	int n = (int)strlen(buf);
	if ((int)strlen(src) > n) {
		while (n > 0 && nv_textw(s, buf) + nv_textw(s, "...") > maxw) {
			n--;
			while (n > 0 && ((unsigned char)buf[n - 1] & 0xC0) == 0x80)
				n--;
			buf[n] = 0;
		}
		strcat(buf, "...");
	}
}

/* ---------- snapshot of the agent state (drawn without holding mu) ---------- */

struct snap_msg {
	int role, tstate, tool_ms, via_mcp, len;
	unsigned hash;
	char tool[AI_AGENT_TOOL_NAME];
	char args[200];
	char text[SNAP_TEXT];
};

static struct {
	struct snap_msg m[AI_AGENT_MAX_MSGS];
	int n;
	int busy, phase, turn_rc, attempts, pending_confirm;
	int agent_mode, prompt_tools, mcp_online;
	int stream_len;
	char status[160], error[200];
	char stream_text[SNAP_TEXT];
	char endpoint[96], mcp_endpoint[96];
	long long turn_start_ms, phase_start_ms;
} S;

static unsigned fnv1a(const char *s, int n)
{
	unsigned h = 2166136261u;
	for (int i = 0; i < n; i++) {
		h ^= (unsigned char)s[i];
		h *= 16777619u;
	}
	return h;
}

static void snapshot(void)
{
	if (!A)
		return;
	if (V)
		ai_voice_info_get(V, &VI);
	pthread_mutex_lock(&A->mu);
	int n = A->nmsgs;
	if (n < 0)
		n = 0;
	if (n > AI_AGENT_MAX_MSGS)
		n = AI_AGENT_MAX_MSGS;
	S.n = n;
	for (int i = 0; i < n; i++) {
		struct ai_msg *m = &A->msgs[i];
		struct snap_msg *d = &S.m[i];
		d->role = m->role;
		d->tstate = m->tstate;
		d->tool_ms = m->tool_ms;
		d->via_mcp = m->via_mcp;
		snprintf(d->tool, sizeof(d->tool), "%s", m->tool);
		snprintf(d->args, sizeof(d->args), "%s", m->args ? m->args : "");
		const char *t = m->text ? m->text : "";
		int l = (int)strlen(t);
		if (l > SNAP_TEXT - 1)
			l = SNAP_TEXT - 1;
		memcpy(d->text, t, (size_t)l);
		d->text[l] = 0;
		d->len = l;
		d->hash = fnv1a(d->text, l);
	}
	S.busy = A->busy;
	S.phase = A->phase;
	S.turn_rc = A->turn_rc;
	S.attempts = A->attempts;
	S.pending_confirm = A->pending_confirm;
	S.agent_mode = A->agent_mode;
	S.prompt_tools = A->prompt_tools;
	S.mcp_online = A->mcp_online;
	snprintf(S.status, sizeof(S.status), "%s", A->status);
	snprintf(S.error, sizeof(S.error), "%s", A->error);
	int sl = A->stream_len;
	if (sl < 0)
		sl = 0;
	if (sl > SNAP_TEXT - 1)
		sl = SNAP_TEXT - 1;
	memcpy(S.stream_text, A->stream_text, (size_t)sl);
	S.stream_text[sl] = 0;
	S.stream_len = sl;
	snprintf(S.endpoint, sizeof(S.endpoint), "%s", A->endpoint);
	snprintf(S.mcp_endpoint, sizeof(S.mcp_endpoint), "%s", A->mcp_endpoint);
	S.turn_start_ms = A->turn_start_ms;
	S.phase_start_ms = A->phase_start_ms;
	pthread_mutex_unlock(&A->mu);
}

/* ---------- word wrap cache ---------- */

struct bub_cache {
	unsigned hash;
	int len, state, s, maxw, valid;
	int nlines, trunc;
	int off[BUB_MAX_LINES];
	short ln[BUB_MAX_LINES];
};

static struct bub_cache g_cache[AI_AGENT_MAX_MSGS + 4];   /* + stream/error */

static int next_utf8(const char *s, int i, int tl)
{
	if (i >= tl)
		return tl;
	i++;
	while (i < tl && ((unsigned char)s[i] & 0xC0) == 0x80)
		i++;
	return i;
}

static void push_line(struct bub_cache *c, int off, int len)
{
	if (c->nlines < BUB_MAX_LINES) {
		c->off[c->nlines] = off;
		c->ln[c->nlines] = (short)(len > 30000 ? 30000 : len);
		c->nlines++;
	} else {
		c->trunc = 1;
	}
}

static void wrap_compute(struct bub_cache *c, const char *text, int s, int maxw)
{
	c->nlines = 0;
	c->trunc = 0;
	int tl = (int)strlen(text);
	char cand[1536];
	int i = 0;
	while (i < tl) {
		if (text[i] == '\n') {
			push_line(c, i, 0);
			i++;
			continue;
		}
		int pend = i;
		while (pend < tl && text[pend] != '\n')
			pend++;
		int pos = i;
		int line_start = pos;
		while (pos < pend) {
			while (pos < pend && text[pos] == ' ')
				pos++;
			if (pos >= pend)
				break;
			int we = pos;
			while (we < pend && text[we] != ' ')
				we++;
			int take = we - line_start;
			if (take > (int)sizeof(cand) - 1)
				take = (int)sizeof(cand) - 1;
			memcpy(cand, text + line_start, (size_t)take);
			cand[take] = 0;
			if (nv_textw(s, cand) <= maxw) {
				pos = we;
				continue;
			}
			if (pos > line_start) {
				int lend = pos;
				while (lend > line_start && text[lend - 1] == ' ')
					lend--;
				push_line(c, line_start, lend - line_start);
				line_start = pos;
				continue;
			}
			/* single word wider than maxw: split at a char boundary */
			int cut = line_start;
			int fit = line_start;
			while (cut < we) {
				int nc = next_utf8(text, cut, we);
				int l2 = nc - line_start;
				if (l2 > (int)sizeof(cand) - 1)
					break;
				memcpy(cand, text + line_start, (size_t)l2);
				cand[l2] = 0;
				if (nv_textw(s, cand) > maxw && cut > line_start)
					break;
				fit = nc;
				cut = nc;
			}
			if (fit <= line_start)
				fit = next_utf8(text, line_start, we);
			push_line(c, line_start, fit - line_start);
			line_start = fit;
			pos = fit;
		}
		if (line_start < pend) {
			int lend = pend;
			while (lend > line_start && text[lend - 1] == ' ')
				lend--;
			if (lend > line_start)
				push_line(c, line_start, lend - line_start);
		}
		i = pend;
		if (i < tl && text[i] == '\n')
			i++;
	}
	if (c->nlines == 0)
		push_line(c, 0, 0);
}

/* get the (cached) wrap of `text`; idx picks the cache slot */
static struct bub_cache *wrap_get(int idx, const char *text, int len,
				  unsigned hash, int state, int s, int maxw)
{
	struct bub_cache *c = &g_cache[idx];
	if (c->valid && c->hash == hash && c->len == len && c->state == state &&
	    c->s == s && c->maxw == maxw)
		return c;
	wrap_compute(c, text, s, maxw);
	c->valid = 1;
	c->hash = hash;
	c->len = len;
	c->state = state;
	c->s = s;
	c->maxw = maxw;
	return c;
}

/* ---------- drawing: conversation ---------- */

static void draw_kb_geom(void)
{
	if (kb_open)
		kb_layout(kb_page, dp(24), 1, &kb_g);
}

static int header_bottom(void) { return sbh + dp(64); }
static int input_bar_h(void) { return dp(62); }

static int input_bar_top(void)
{
	int bottom = kb_open ? kb_g.y : H() - gbot;
	return bottom - input_bar_h();
}

static int sheet_h(void) { return dp(158); }
static int sheet_y(void) { return input_bar_top() - sheet_h() - dp(8); }

static int is_confirm_pending(void)
{
	return S.pending_confirm >= 0;
}

static const char *state_word(int st)
{
	switch (st) {
	case AI_TS_PENDING: return "Chờ xác nhận";
	case AI_TS_RUNNING: return "Đang chạy…";
	case AI_TS_OK: return "Xong";
	case AI_TS_ERR: return "Lỗi";
	case AI_TS_DENIED: return "Đã huỷ";
	default: return "…";
	}
}

static uint32_t state_color(int st)
{
	switch (st) {
	case AI_TS_OK: return NV_DONE;
	case AI_TS_ERR: return NV_DANGER;
	case AI_TS_DENIED: return NV_WARN;
	case AI_TS_PENDING: return NV_WARN;
	case AI_TS_RUNNING: return NV_ACCENT;
	default: return NV_DIM;
	}
}

/* layout a text bubble; returns height in px */
static int layout_text_bubble(int slot, const char *text, int s, int maxw)
{
	int len = (int)strlen(text);
	struct bub_cache *c = wrap_get(slot, text, len, fnv1a(text, len), 0, s,
				       maxw);
	return dp(9) * 2 + c->nlines * line_h(s);
}

static int layout_tool_card(int idx, struct snap_msg *m, int *nlines_out,
			    int *trunc_out)
{
	int card_x = margin + dp(34);
	int card_w = W() - margin - card_x;
	int inner_w = card_w - dp(24);
	int s = 2;
	char clean[SNAP_TEXT];
	/* result text: strip a leading "Nội dung ...:" header? keep as-is */
	snprintf(clean, sizeof(clean), "%s", m->text);
	struct bub_cache *c = wrap_get(idx, clean, (int)strlen(clean), m->hash,
				       m->tstate, s, inner_w);
	int nl = c->nlines;
	int trunc = c->trunc;
	if (nl > 10) {
		nl = 10;
		trunc = 1;
	}
	*nlines_out = nl;
	*trunc_out = trunc;
	int h = dp(9) * 2 + line_h(2) * 2;
	if (m->args[0] && strcmp(m->args, "{}"))
		h += line_h(2);
	if (nl > 0 && (m->tstate == AI_TS_OK || m->tstate == AI_TS_ERR))
		h += dp(7) + (nl + (trunc ? 1 : 0)) * line_h(2);
	return h;
}

static void draw_bubble_lines(int x, int y, int s, uint32_t rgb,
			      const char *text, struct bub_cache *c, int max_lines)
{
	char tmp[1536];
	int nl = c->nlines < max_lines ? c->nlines : max_lines;
	int lh = line_h(s);
	for (int i = 0; i < nl; i++) {
		int off = c->off[i];
		int len = c->ln[i];
		if (len > (int)sizeof(tmp) - 1)
			len = (int)sizeof(tmp) - 1;
		memcpy(tmp, text + off, (size_t)len);
		tmp[len] = 0;
		if (tmp[0])
			nv_text(x, y + dp(1) + i * lh, s, rgb, tmp);
	}
}

struct conv_item {
	int type;   /* 0 user, 1 assistant, 2 tool, 3 stream, 4 notice */
	int idx;    /* snapshot index or cache slot */
	int h, y;
	int nlines, trunc;
};

#define MAX_ITEMS (AI_AGENT_MAX_MSGS + 4)
static struct conv_item g_items[MAX_ITEMS];
static int g_nitems;

static void build_stream_text(char *out, int cap)
{
	if (S.stream_len > 0) {
		snprintf(out, cap, "%s", S.stream_text);
		int l = (int)strlen(out);
		if (l + 3 < cap) {
			out[l] = ' ';
			out[l + 1] = '|';
			out[l + 2] = 0;
		}
		return;
	}
	char st[200];
	snprintf(st, sizeof(st), "%s", S.status[0] ? S.status : "Đang xử lý…");
	int nd = 1 + (int)((now_ms() / 400) % 3);
	char dot[4] = "";
	for (int i = 0; i < nd && i < 3; i++) {
		dot[i] = '.';
		dot[i + 1] = 0;
	}
	snprintf(out, cap, "%s%s", st, dot);
}

/* compute items and their heights; does not draw */
static void layout_items(void)
{
	g_nitems = 0;
	int user_maxw = W() - 2 * margin - dp(48);
	int assist_maxw = W() - 2 * margin - dp(34) - dp(24);
	int tool_inner_w = W() - margin - (margin + dp(34)) - dp(24);
	int y = 0;

	for (int i = 0; i < S.n; i++) {
		struct snap_msg *m = &S.m[i];
		if (m->role == AI_ROLE_HIDDEN || m->role == AI_ROLE_USER) {
			if (m->role == AI_ROLE_USER) {
				int h = layout_text_bubble(i, m->text, 3,
							   user_maxw - dp(24));
				struct conv_item *it = &g_items[g_nitems++];
				it->type = 0;
				it->idx = i;
				it->h = h;
				it->y = y;
				y += h + dp(9);
			}
			continue;
		}
		if (m->role == AI_ROLE_TOOL) {
			int nl, tr;
			int h = layout_tool_card(i, m, &nl, &tr);
			struct conv_item *it = &g_items[g_nitems++];
			it->type = 2;
			it->idx = i;
			it->h = h;
			it->nlines = nl;
			it->trunc = tr;
			it->y = y;
			y += h + dp(9);
			continue;
		}
		/* assistant */
		if (!m->text[0])
			continue;
		int h = layout_text_bubble(i, m->text, 3, assist_maxw - dp(24));
		struct conv_item *it = &g_items[g_nitems++];
		it->type = 1;
		it->idx = i;
		it->h = h;
		it->y = y;
		y += h + dp(9);
	}

	/* transient bubbles at the end */
	int slot = AI_AGENT_MAX_MSGS;
	if (S.busy && S.pending_confirm < 0) {
		char stxt[SNAP_TEXT];
		build_stream_text(stxt, sizeof(stxt));
		int h = layout_text_bubble(slot, stxt, 3, assist_maxw - dp(24));
		struct conv_item *it = &g_items[g_nitems++];
		it->type = 3;
		it->idx = slot;
		it->h = h;
		it->y = y;
		y += h + dp(9);
	} else if (!S.busy && S.phase == AI_PHASE_ERROR && S.error[0]) {
		char etxt[SNAP_TEXT];
		snprintf(etxt, sizeof(etxt), "Lỗi: %s", S.error);
		int h = layout_text_bubble(slot + 1, etxt, 3,
					   assist_maxw - dp(24));
		struct conv_item *it = &g_items[g_nitems++];
		it->type = 4;
		it->idx = slot + 1;
		it->h = h;
		it->y = y;
		y += h + dp(9);
	} else if (!S.busy && S.phase == AI_PHASE_ABORTED && S.n > 0 &&
		   S.m[S.n - 1].role == AI_ROLE_USER) {
		const char *atxt = "Đã dừng tạo câu trả lời.";
		int h = layout_text_bubble(slot + 1, atxt, 3,
					   assist_maxw - dp(24));
		struct conv_item *it = &g_items[g_nitems++];
		it->type = 4;
		it->idx = slot + 1;
		it->h = h;
		it->y = y;
		y += h + dp(9);
	}
	g_total_h = y;
}

static void draw_items(int view_top, int view_bottom)
{
	int user_maxw = W() - 2 * margin - dp(48);
	int assist_maxw = W() - 2 * margin - dp(34) - dp(24);
	int views = view_bottom - view_top;
	int base;
	if (g_total_h <= views) {
		base = view_top + dp(6);
	} else {
		int max_scroll = g_total_h - views;
		if (scroll_up < 0)
			scroll_up = 0;
		if (scroll_up > max_scroll)
			scroll_up = max_scroll;
		base = view_top - max_scroll + scroll_up;
	}

	for (int k = 0; k < g_nitems; k++) {
		struct conv_item *it = &g_items[k];
		int y = base + it->y;
		if (y + it->h < view_top || y > view_bottom)
			continue;

		if (it->type == 0) {
			/* user bubble, right aligned, accent */
			struct snap_msg *m = &S.m[it->idx];
			struct bub_cache *c = wrap_get(it->idx, m->text, m->len,
						       m->hash, 0, 3,
						       user_maxw - dp(24));
			int maxlw = 0;
			char tmp[1536];
			for (int i = 0; i < c->nlines; i++) {
				int len = c->ln[i];
				if (len > (int)sizeof(tmp) - 1)
					len = (int)sizeof(tmp) - 1;
				memcpy(tmp, m->text + c->off[i], (size_t)len);
				tmp[len] = 0;
				int w = nv_textw(3, tmp);
				if (w > maxlw)
					maxlw = w;
			}
			int bw = maxlw + dp(24);
			if (bw > user_maxw)
				bw = user_maxw;
			if (bw < dp(48))
				bw = dp(48);
			int bx = W() - margin - bw;
			nv_rrect(bx, y, bw, it->h, dp(18), NV_ACCENT);
			draw_bubble_lines(bx + dp(12), y, 3, NV_ON_ACCENT,
					  m->text, c, BUB_MAX_LINES);
		} else if (it->type == 1 || it->type == 3 || it->type == 4) {
			const char *text;
			int len;
			unsigned hash;
			int slot = it->idx;
			char stxt[SNAP_TEXT], etxt[SNAP_TEXT];
			uint32_t txt_rgb = NV_TEXT;
			if (it->type == 1) {
				text = S.m[it->idx].text;
				len = S.m[it->idx].len;
				hash = S.m[it->idx].hash;
			} else if (it->type == 3) {
				build_stream_text(stxt, sizeof(stxt));
				text = stxt;
				len = (int)strlen(stxt);
				hash = fnv1a(stxt, len);
				if (S.stream_len == 0)
					txt_rgb = NV_DIM;
			} else {
				if (S.phase == AI_PHASE_ERROR && S.error[0])
					snprintf(etxt, sizeof(etxt), "Lỗi: %s",
						 S.error);
				else
					snprintf(etxt, sizeof(etxt),
						 "Đã dừng tạo câu trả lời.");
				text = etxt;
				len = (int)strlen(etxt);
				hash = fnv1a(etxt, len);
				txt_rgb = S.phase == AI_PHASE_ERROR ? NV_DANGER :
					  NV_DIM;
			}
			struct bub_cache *c = wrap_get(slot, text, len, hash,
						       it->type == 3 ?
						       (S.stream_len == 0 ? 7 : 8) : 0,
						       3, assist_maxw - dp(24));
			int maxlw = 0;
			char tmp[1536];
			for (int i = 0; i < c->nlines; i++) {
				int l2 = c->ln[i];
				if (l2 > (int)sizeof(tmp) - 1)
					l2 = (int)sizeof(tmp) - 1;
				memcpy(tmp, text + c->off[i], (size_t)l2);
				tmp[l2] = 0;
				int w = nv_textw(3, tmp);
				if (w > maxlw)
					maxlw = w;
			}
			int bw = maxlw + dp(24);
			if (bw > assist_maxw)
				bw = assist_maxw;
			if (bw < dp(48))
				bw = dp(48);
			/* avatar chip */
			int av = dp(26);
			nv_rrect(margin, y + dp(1), av, av, av / 2, NV_ACCENT_SOFT);
			tcenter(margin + av / 2, y + dp(1), av, 2, NV_ACCENT, "AI");
			int bx = margin + dp(34);
			nv_rrect(bx, y, bw, it->h, dp(18),
				 it->type == 4 ? NV_PANEL : NV_PANEL);
			draw_bubble_lines(bx + dp(12), y, 3, txt_rgb, text, c,
					  BUB_MAX_LINES);
		} else if (it->type == 2) {
			struct snap_msg *m = &S.m[it->idx];
			int card_x = margin + dp(34);
			int card_w = W() - margin - card_x;
			int inner_w = card_w - dp(24);
			nv_rrect(card_x, y, card_w, it->h, dp(16), NV_PANEL2);
			/* tool icon dot */
			int av = dp(26);
			nv_rrect(margin, y + dp(8), av, av, av / 2, NV_PANEL2);
			nv_icon(margin + av / 2, y + dp(8) + av / 2, dp(16),
				NV_DIM, 0xe8b8);
			const struct ai_tool *t = ai_tool_find(m->tool);
			const char *title = t && t->summary ? t->summary : m->tool;
			char tb[128];
			trunc_to(tb, sizeof(tb), 2, inner_w, title);
			tleft(card_x + dp(12), y + dp(9), line_h(2), 2, NV_TEXT, tb);
			/* state + transport line */
			int ry = y + dp(9) + line_h(2);
			char meta[160];
			if (m->tstate == AI_TS_OK || m->tstate == AI_TS_ERR) {
				snprintf(meta, sizeof(meta), "%s · qua %s · %d ms",
					 state_word(m->tstate),
					 m->via_mcp ? "MCP" : "nội bộ",
					 m->tool_ms);
			} else {
				snprintf(meta, sizeof(meta), "%s",
					 state_word(m->tstate));
			}
			tleft(card_x + dp(12), ry, line_h(2), 2,
			      state_color(m->tstate), meta);
			int cy = ry + line_h(2);
			if (m->args[0] && strcmp(m->args, "{}")) {
				char ab[200];
				trunc_to(ab, sizeof(ab), 2, inner_w, m->args);
				tleft(card_x + dp(12), cy, line_h(2), 2,
				      NV_FAINT, ab);
				cy += line_h(2);
			}
			if (it->nlines > 0 && (m->tstate == AI_TS_OK ||
					       m->tstate == AI_TS_ERR)) {
				nv_fill(card_x + dp(12), cy + dp(2),
					inner_w, 1, NV_DIVIDER);
				cy += dp(7);
				struct bub_cache *c = wrap_get(it->idx, m->text,
							       m->len, m->hash,
							       m->tstate, 2,
							       inner_w);
				char tmp[1536];
				int nl = it->nlines;
				for (int i = 0; i < nl; i++) {
					int l2 = c->ln[i];
					if (l2 > (int)sizeof(tmp) - 1)
						l2 = (int)sizeof(tmp) - 1;
					memcpy(tmp, m->text + c->off[i],
					       (size_t)l2);
					tmp[l2] = 0;
					if (tmp[0])
						nv_text(card_x + dp(12),
							cy + i * line_h(2), 2,
							NV_DIM, tmp);
				}
				if (it->trunc)
					nv_text(card_x + dp(12),
						cy + nl * line_h(2), 2,
						NV_FAINT, "…");
			}
		}
	}
}

/* ---------- drawing: welcome screen ---------- */

static const char *CHIPS[] = {
	"Pin còn bao nhiêu?",
	"Mạng Wi-Fi thế nào?",
	"Xem cài đặt hệ thống",
	"Liệt kê tệp /opt/state",
};
#define NCHIPS ((int)(sizeof(CHIPS) / sizeof(CHIPS[0])))

static int chip_rect(int i, int *x, int *y, int *w, int *h)
{
	int cw = nv_textw(3, CHIPS[i]) + dp(40);
	if (cw > W() - 2 * margin)
		cw = W() - 2 * margin;
	*x = (W() - cw) / 2;
	*y = header_bottom() + dp(214) + i * (dp(42) + dp(10));
	*w = cw;
	*h = dp(42);
	return 1;
}

static void draw_welcome(int view_top, int view_bottom)
{
	(void)view_bottom;
	int cx = W() / 2;
	int y = view_top + dp(56);
	int d = dp(76);
	nv_rrect(cx - d / 2, y, d, d, d / 2, NV_ACCENT_SOFT);
	tcenter(cx, y, d, 5, NV_ACCENT, "AI");
	y += d + dp(18);
	tcenter(cx, y, dp(38), 5, NV_TEXT, "Nova AI");
	y += dp(44);
	tcenter(cx, y, dp(20), 2, NV_DIM,
		"Trợ lý AI cục bộ trên NovaLinux · Agent + MCP");
	y += dp(28);
	tcenter(cx, y, dp(20), 2, NV_FAINT,
		"Hỏi về pin, Wi-Fi, tệp, cài đặt… hoặc trò chuyện với mô hình");
	for (int i = 0; i < NCHIPS; i++) {
		int rx, ry, rw, rh;
		chip_rect(i, &rx, &ry, &rw, &rh);
		if (ry + rh < view_top || ry > view_bottom)
			continue;
		nv_rrect(rx, ry, rw, rh, dp(21), NV_PANEL);
		tcenter(cx, ry, rh, 3, NV_TEXT, CHIPS[i]);
	}
}

/* ---------- drawing: chrome ---------- */

static void draw_status(void)
{
	struct nv_status_info si;
	nv_status_collect(&si);
	nv_status_bar(&si, NV_TEXT, NV_DIM);
}

static void fmt_elapsed(char *out, int cap, long long from_ms)
{
	long long s = (now_ms() - from_ms) / 1000;
	if (s < 0)
		s = 0;
	if (s < 60)
		snprintf(out, cap, "%lld giây", s);
	else
		snprintf(out, cap, "%lld:%02lld", s / 60, s % 60);
}

static void draw_header(void)
{
	int hb = header_bottom();
	nv_fill(0, 0, W(), hb, NV_BG);
	draw_status();
	int y0 = sbh + dp(6);
	int bh = dp(56);

	/* back button */
	int bb = dp(36);
	nv_rrect(margin, y0 + dp(10), bb, bb, bb / 2, NV_PANEL2);
	nv_icon(margin + bb / 2, y0 + dp(10) + bb / 2, dp(22), NV_TEXT, 0xe5c4);

	int tx = margin + dp(46);
	int right_w = bb + dp(8) + dp(70) + dp(8) + bb;
	int tmaxw = W() - margin - right_w - dp(10) - tx;
	char title[64] = "Nova AI";
	tleft(tx, y0 + dp(2), dp(28), 4, NV_TEXT, title);

	char sub[220];
	uint32_t subc = NV_DIM;
	if (VI.state == AI_VOICE_LISTENING || VI.state == AI_VOICE_TRANSCRIBING ||
	    VI.state == AI_VOICE_SPEAKING) {
		/* voice status wins over the agent line while it is active */
		snprintf(sub, sizeof(sub), "%s", VI.msg[0] ? VI.msg : "…");
		subc = VI.state == AI_VOICE_LISTENING ? NV_DANGER :
		       VI.state == AI_VOICE_TRANSCRIBING ? NV_WARN : NV_ACCENT;
	} else if (S.busy) {
		char el[32];
		fmt_elapsed(el, sizeof(el), S.turn_start_ms);
		const char *st = S.status[0] ? S.status : "Đang xử lý…";
		if (S.phase == AI_PHASE_THINK && S.attempts > 0)
			st = "Đang thử lại…";
		snprintf(sub, sizeof(sub), "%s  %s", st, el);
		subc = NV_ACCENT;
	} else if (S.phase == AI_PHASE_DONE || S.phase == AI_PHASE_ABORTED) {
		snprintf(sub, sizeof(sub), "%s", S.status[0] ? S.status : "Xong");
	} else if (S.phase == AI_PHASE_ERROR) {
		snprintf(sub, sizeof(sub), "%s",
			 S.error[0] ? S.error : "Có lỗi xảy ra.");
		subc = NV_DANGER;
	} else {
		snprintf(sub, sizeof(sub), "Agent: %s · MCP %s",
			 S.agent_mode ? "Bật" : "Tắt", S.mcp_endpoint);
	}
	char stb[220];
	trunc_to(stb, sizeof(stb), 2, tmaxw, sub);
	tleft(tx, y0 + dp(31), dp(18), 2, subc, stb);

	/* speaker (TTS) toggle: volume_up when reading replies aloud */
	int vx = W() - margin - bb - dp(8) - dp(70) - dp(8) - bb;
	nv_rrect(vx, y0 + dp(10), bb, bb, bb / 2,
		 VI.tts_on ? NV_ACCENT_SOFT : NV_PANEL2);
	nv_icon(vx + bb / 2, y0 + dp(10) + bb / 2, dp(20),
		VI.tts_on ? NV_ACCENT : NV_DIM, VI.tts_on ? 0xe050 : 0xe04f);

	/* agent toggle pill */
	int pw = dp(70), ph = dp(30);
	int px = W() - margin - bb - dp(8) - pw;
	int py = y0 + dp(13);
	nv_rrect(px, py, pw, ph, ph / 2,
		 S.agent_mode ? NV_ACCENT_SOFT : NV_PANEL2);
	int dot = dp(8);
	nv_rrect(px + dp(10), py + (ph - dot) / 2, dot, dot, dot / 2,
		 S.agent_mode ? NV_ACCENT : NV_FAINT);
	tcenter(px + pw / 2 + dp(5), py, ph, 2,
		S.agent_mode ? NV_ACCENT : NV_DIM, "Agent");

	/* clear conversation */
	int cx = W() - margin - bb;
	nv_rrect(cx, y0 + dp(10), bb, bb, bb / 2, NV_PANEL2);
	nv_icon(cx + bb / 2, y0 + dp(10) + bb / 2, dp(20), NV_TEXT, 0xe872);
}

/* voice status strip just above the input bar (or the confirm sheet) */
static void draw_voice_banner(void)
{
	if (VI.state == AI_VOICE_IDLE && !VI.msg[0])
		return;
	int h = dp(38);
	int by = input_bar_top() - h - dp(8);
	if (is_confirm_pending())
		by = sheet_y() - h - dp(8);
	if (by < header_bottom() + dp(4))
		by = header_bottom() + dp(4);
	int bx = margin, bw = W() - 2 * margin;
	nv_rrect(bx, by, bw, h, h / 2, NV_PANEL);
	uint32_t dc = NV_DIM, tc = NV_TEXT;
	if (VI.state == AI_VOICE_LISTENING) {
		dc = NV_DANGER;
	} else if (VI.state == AI_VOICE_TRANSCRIBING) {
		dc = NV_WARN;
	} else if (VI.state == AI_VOICE_SPEAKING) {
		dc = NV_ACCENT;
	} else if (VI.state == AI_VOICE_ERROR) {
		dc = NV_WARN;
		tc = NV_WARN;
	}
	int dot = dp(10);
	nv_rrect(bx + dp(16), by + (h - dot) / 2, dot, dot, dot / 2, dc);
	char txt[240];
	if (VI.state == AI_VOICE_LISTENING) {
		int ms = VI.rec_ms;
		if (ms < 0)
			ms = 0;
		snprintf(txt, sizeof(txt), "Đang nghe… %d.%d/%ds · chạm mic để dừng",
			 ms / 1000, (ms % 1000) / 100, VI.rec_secs);
	} else if (VI.state == AI_VOICE_TRANSCRIBING) {
		snprintf(txt, sizeof(txt), "Đang nhận dạng giọng nói…");
	} else if (VI.state == AI_VOICE_SPEAKING) {
		snprintf(txt, sizeof(txt), "Đang nói… · chạm mic để ngắt lời");
	} else {
		snprintf(txt, sizeof(txt), "%s", VI.msg[0] ? VI.msg : "…");
	}
	char tb[240];
	trunc_to(tb, sizeof(tb), 2, bw - dp(46), txt);
	tleft(bx + dp(34), by, h, 2, tc, tb);
}

/* ---- shared copy/paste selection (nova-copypaste) ---- */

static void ai_input_geom(int *fx, int *fy, int *fw, int *fh)
{
	int top = input_bar_top();
	int h = input_bar_h();
	int btn_w = S.busy ? dp(72) : dp(64);
	int bx = W() - margin - btn_w;
	int mb = dp(46);
	int mx = bx - dp(8) - mb;
	*fx = margin;
	*fy = top + dp(8);
	*fw = mx - dp(8) - margin;
	*fh = mb;
}

static int ai_input_start(void)
{
	int fx, fy, fw, fh, inner, start = 0;
	ai_input_geom(&fx, &fy, &fw, &fh);
	inner = fw - dp(28);
	while (start < input_len) {
		if (nv_textw(3, input + start) + dp(4) <= inner)
			break;
		start = next_utf8(input, start, input_len);
	}
	return start;
}

static size_t ai_input_offset_at(int x)
{
	int fx, fy, fw, fh, start, rel;
	ai_input_geom(&fx, &fy, &fw, &fh);
	start = ai_input_start();
	rel = x - (fx + dp(16));
	if (rel < 0)
		rel = 0;
	return (size_t)start +
	       (size_t)nv_cp_hit_offset(input + start,
					(size_t)(input_len - start), rel, 3);
}

static void ai_cp_toolbar_update(void)
{
	int fx, fy, fw, fh;
	ai_input_geom(&fx, &fy, &fw, &fh);
	if (!ai_cp_mode || ai_sel.dragging) {
		nv_cp_toolbar_hide(&ai_cp_tb);
		return;
	}
	nv_cp_toolbar_plan(&ai_cp_tb, NULL, fx, fy, fw, fh, W(), H(),
			   sbh + dp(4),
			   input_bar_top() + input_bar_h() - dp(2),
			   nv_cp_has_selection(&ai_sel), 1, nv_cp_has_text());
}

static void ai_cp_apply(int action)
{
	size_t len = (size_t)input_len;
	int n = -1;
	switch (action) {
	case NV_CP_ACTION_COPY:
		n = nv_cp_copy(&ai_sel, input, len);
		break;
	case NV_CP_ACTION_CUT:
		n = nv_cp_cut(&ai_sel, input, &len);
		if (n >= 0)
			input_len = (int)len;
		break;
	case NV_CP_ACTION_PASTE:
		if (!nv_cp_has_selection(&ai_sel))
			nv_cp_collapse(&ai_sel, len);
		n = nv_cp_paste(&ai_sel, input, &len, sizeof(input), 0);
		if (n >= 0)
			input_len = (int)len;
		break;
	case NV_CP_ACTION_SELECT_ALL:
		if (len) {
			nv_cp_select_all(&ai_sel, len);
			n = (int)len;
		}
		break;
	default:
		break;
	}
	if (action == NV_CP_ACTION_SELECT_ALL) {
		ai_cp_mode = n > 0;
	} else {
		ai_cp_mode = 0;
		nv_cp_toolbar_hide(&ai_cp_tb);
		nv_cp_collapse(&ai_sel, (size_t)input_len);
	}
	(void)n;
}

static void ai_cp_long(int x, int y)
{
	/* Long press on Dán opens the shared clipboard history sheet. */
	if (nv_cp_toolbar_hit(&ai_cp_tb, x, y) == NV_CP_ACTION_PASTE) {
		nv_cliph_open(&ai_cliph, W(), H());
		nv_cp_toolbar_hide(&ai_cp_tb);
		return;
	}
	int fx, fy, fw, fh;
	ai_input_geom(&fx, &fy, &fw, &fh);
	if (x < fx || x >= fx + fw || y < fy || y >= fy + fh)
		return;
	ai_cp_mode = 1;
	if (!nv_cp_select_word_or_line(&ai_sel, input, (size_t)input_len,
				       ai_input_offset_at(x)))
		nv_cp_collapse(&ai_sel, ai_input_offset_at(x));
	ai_sel.dragging = 1;
	nv_cp_toolbar_hide(&ai_cp_tb);
}

static void ai_cp_move(int x, int y)
{
	if (!ai_sel.dragging)
		return;
	nv_cp_extend(&ai_sel, ai_input_offset_at(x), (size_t)input_len);
	ai_sel.dragging = 1;
}

static void ai_cp_drop(void)
{
	ai_sel.dragging = 0;
}

static void ai_cp_action_name(const char *name)
{
	int act = 0;
	if (!strcmp(name, "copy"))
		act = NV_CP_ACTION_COPY;
	else if (!strcmp(name, "cut"))
		act = NV_CP_ACTION_CUT;
	else if (!strcmp(name, "paste"))
		act = NV_CP_ACTION_PASTE;
	else if (!strcmp(name, "all") || !strcmp(name, "selectall"))
		act = NV_CP_ACTION_SELECT_ALL;
	if (act)
		ai_cp_apply(act);
}

static void ai_cp_dump(void)
{
	FILE *o = fopen(DBG_DIR "/ai_cp.txt", "w");
	char clip[160];
	if (!o)
		return;
	clip[0] = 0;
	nv_clip_latest_text(clip, sizeof(clip));
	fprintf(o, "input=[%s] len=%d sel=%d,%zu,%zu dragging=%d mode=%d "
		   "tb=%d,%d,%d,%d,%d clip=[%s]\n",
		input, input_len, ai_sel.active, ai_sel.anchor, ai_sel.focus,
		ai_sel.dragging, ai_cp_mode, ai_cp_tb.visible, ai_cp_tb.x,
		ai_cp_tb.y, ai_cp_tb.w, ai_cp_tb.h, clip);
	fclose(o);
}

static void ai_input_drop_selection(void)
{
	size_t len = (size_t)input_len;
	if (nv_cp_has_selection(&ai_sel)) {
		nv_cp_delete(&ai_sel, input, &len);
		input_len = (int)len;
	}
	ai_cp_mode = 0;
	nv_cp_toolbar_hide(&ai_cp_tb);
	nv_cp_collapse(&ai_sel, (size_t)input_len);
}

static void draw_input_bar(void)
{
	int top = input_bar_top();
	int h = input_bar_h();
	nv_fill(0, top, W(), h, NV_BG);
	int fh = dp(46);
	int fy = top + dp(8);
	int btn_w = S.busy ? dp(72) : dp(64);
	int bx = W() - margin - btn_w;
	/* mic button sits between the text field and the send button */
	int mb = fh;
	int mx = bx - dp(8) - mb;
	int fx = margin;
	int fw = mx - dp(8) - margin;
	nv_rrect(fx, fy, fw, fh, fh / 2,
		 kb_open || input_len ? NV_PANEL2 : NV_PANEL);
	if (input_len == 0) {
		tleft(fx + dp(16), fy, fh, 3,
		      NV_FAINT, kb_open ? "Nhập tin nhắn…" : "Hỏi Nova AI…");
	} else {
		/* show the tail that fits, with selection highlight + cursor */
		int start = ai_input_start();
		const char *vis = input + start;
		int vis_len = input_len - start;
		if (nv_cp_has_selection(&ai_sel)) {
			size_t ss, se;
			nv_cp_range(&ai_sel, &ss, &se);
			if (se > (size_t)start) {
				size_t a = ss > (size_t)start ? ss - (size_t)start : 0;
				size_t b = se > (size_t)start ? se - (size_t)start : 0;
				int xa = fx + dp(16) + nv_cp_text_width(vis, a, 3);
				int xb = fx + dp(16) + nv_cp_text_width(vis, b, 3);
				if (xb < xa + dp(4))
					xb = xa + dp(4);
				if (xb > fx + fw - dp(6))
					xb = fx + fw - dp(6);
				if (xa < fx + fw - dp(6))
					nv_fill(xa, fy + dp(9), xb - xa, dp(28),
						NV_ACCENT_SOFT);
			}
		}
		tleft(fx + dp(16), fy, fh, 3, NV_TEXT, vis);
		if (kb_open) {
			int tw = nv_textw(3, vis);
			int cx = fx + dp(16) + tw + dp(2);
			if (cx + dp(2) < fx + fw)
				nv_fill(cx, fy + dp(11), dp(2), dp(24),
					NV_ACCENT);
		}
		(void)vis_len;
	}
	/* mic button: colour tracks the voice state */
	uint32_t m_bg = NV_PANEL2, m_fg = NV_TEXT;
	if (VI.state == AI_VOICE_LISTENING) {
		m_bg = NV_DANGER;
		m_fg = NV_ON_ACCENT;
	} else if (VI.state == AI_VOICE_TRANSCRIBING) {
		m_bg = NV_WARN;
		m_fg = NV_ON_ACCENT;
	} else if (VI.state == AI_VOICE_SPEAKING) {
		m_bg = NV_ACCENT_SOFT;
		m_fg = NV_ACCENT;
	}
	nv_rrect(mx, fy, mb, mb, mb / 2, m_bg);
	nv_icon(mx + mb / 2, fy + mb / 2, dp(22), m_fg, 0xe029);

	uint32_t bg = S.busy ? NV_DANGER : NV_ACCENT;
	nv_rrect(bx, fy, btn_w, fh, fh / 2, bg);
	tcenter(bx + btn_w / 2, fy, fh, 3, NV_ON_ACCENT,
		S.busy ? "Dừng" : "Gửi");
	ai_cp_toolbar_update();
}

static void draw_confirm_sheet(void)
{
	int sy = sheet_y();
	int sh = sheet_h();
	int sx = margin;
	int sw = W() - 2 * margin;
	nv_rrect(sx, sy, sw, sh, dp(20), NV_PANEL);
	nv_rrect_outline(sx, sy, sw, sh, dp(20), dp(2), NV_WARN);
	tleft(sx + dp(18), sy + dp(14), dp(24), 3, NV_TEXT,
	      "Cho phép chạy công cụ?");
	struct snap_msg *m = NULL;
	if (S.pending_confirm >= 0 && S.pending_confirm < S.n)
		m = &S.m[S.pending_confirm];
	char what[260];
	if (m) {
		const struct ai_tool *t = ai_tool_find(m->tool);
		snprintf(what, sizeof(what), "%s — %s",
			 t && t->summary ? t->summary : m->tool,
			 m->args[0] ? m->args : "{}");
	} else {
		snprintf(what, sizeof(what), "…");
	}
	char wb[260];
	trunc_to(wb, sizeof(wb), 2, sw - dp(36), what);
	tleft(sx + dp(18), sy + dp(44), line_h(2), 2, NV_DIM, wb);
	tleft(sx + dp(18), sy + dp(44) + line_h(2), line_h(2), 2, NV_FAINT,
	      "Công cụ có thể thay đổi hệ thống. Hãy kiểm tra trước khi đồng ý.");

	int bh = dp(46);
	int bw = (sw - dp(36) - dp(12)) / 2;
	int by = sy + sh - dp(16) - bh;
	nv_rrect(sx + dp(18), by, bw, bh, bh / 2, NV_PANEL3);
	tcenter(sx + dp(18) + bw / 2, by, bh, 3, NV_TEXT, "Huỷ");
	nv_rrect(sx + dp(18) + bw + dp(12), by, bw, bh, bh / 2, NV_ACCENT);
	tcenter(sx + dp(18) + bw + dp(12) + bw / 2, by, bh, 3, NV_ON_ACCENT,
		"Cho phép");
}

static void draw_kb_panel(void)
{
	if (!kb_open)
		return;
	draw_kb_geom();
	nv_fill(0, kb_g.y, W(), H() - kb_g.y, NV_BG);
	if (kb_clip_open) {
		kb_clip_draw(&kb_g, kb_clip_offset);
		return;
	}
	kb_draw_toolbar(&kb_g, NULL);
	kb_draw(&kb_g, kb_page, kb_shift, kb_vi ? 1 : 0, NULL);
	if (kb_voice_status[0]) {
		int ph = dp(34);
		int py = kb_g.y - ph - dp(6);
		if (py < sbh + dp(4))
			py = sbh + dp(4);
		nv_rrect(margin, py, W() - 2 * margin, ph, dp(12), NV_PANEL2);
		char st[180];
		trunc_to(st, sizeof(st), 2, W() - 2 * margin - dp(24),
			 kb_voice_status);
		tcenter(W() / 2, py, ph, 2, NV_TEXT, st);
	}
}

static void draw(void)
{
	snapshot();
	draw_kb_geom();
	nv_fill(0, 0, W(), H(), NV_BG);

	int view_top = header_bottom();
	int view_bottom = input_bar_top() - (is_confirm_pending() ? sheet_h() + dp(8) : 0);
	if (is_confirm_pending())
		view_bottom = sheet_y();
	if (VI.state != AI_VOICE_IDLE || VI.msg[0])
		view_bottom -= dp(46);
	int view_h = view_bottom - view_top;
	if (view_h < dp(60))
		view_h = dp(60);
	g_view_h = view_h;

	int confirm = is_confirm_pending();
	if (confirm)
		nv_capture_region(0, 0, 0, 0);
	else
		nv_capture_region(margin, view_top, W() - 2 * margin, view_h);

	layout_items();
	if (follow_bottom)
		scroll_up = 0;
	if (S.n == 0 && !S.busy && g_nitems == 0)
		draw_welcome(view_top, view_bottom);
	else
		draw_items(view_top, view_bottom);

	draw_header();
	draw_input_bar();
	if (confirm)
		draw_confirm_sheet();
	draw_voice_banner();
	draw_kb_panel();
	if (ai_cp_tb.visible)
		nv_cp_toolbar_draw(&ai_cp_tb, 2);
	/* Last of all: the history sheet covers any app UI below it. */
	nv_cliph_draw(&ai_cliph, 2);
	nv_present();
}

/* ---------- actions ---------- */

static void kb_close(void)
{
	kb_open = 0;
	kb_clip_open = 0;
	kb_telex_end(&tl);
	ai_cp_mode = 0;
	nv_cp_toolbar_hide(&ai_cp_tb);
	nv_cp_collapse(&ai_sel, (size_t)input_len);
	nv_capture_region(0, 0, 0, 0);
}

static void kb_open_input(void)
{
	kb_open = 1;
	kb_page = 0;
	kb_shift = 0;
	kb_clip_open = 0;
	kb_clip_offset = 0;
	kb_telex_end(&tl);
	ai_cp_mode = 0;
	nv_cp_toolbar_hide(&ai_cp_tb);
	nv_cp_collapse(&ai_sel, (size_t)input_len);
}

static void input_addc(char c)
{
	if (nv_cp_has_selection(&ai_sel)) {
		size_t len = (size_t)input_len;
		char t[2] = { c, 0 };
		if (nv_cp_replace(&ai_sel, input, &len, sizeof(input), t, 1, 0) < 0)
			return;
		input_len = (int)len;
		ai_cp_mode = 0;
		nv_cp_toolbar_hide(&ai_cp_tb);
		nv_cp_collapse(&ai_sel, (size_t)input_len);
		return;
	}
	if (input_len < (int)sizeof(input) - 2) {
		input[input_len++] = c;
		input[input_len] = 0;
	}
	ai_cp_mode = 0;
	nv_cp_toolbar_hide(&ai_cp_tb);
	nv_cp_collapse(&ai_sel, (size_t)input_len);
}

static void input_backspace(void)
{
	if (nv_cp_has_selection(&ai_sel)) {
		size_t len = (size_t)input_len;
		nv_cp_delete(&ai_sel, input, &len);
		input_len = (int)len;
		ai_cp_mode = 0;
		nv_cp_toolbar_hide(&ai_cp_tb);
		nv_cp_collapse(&ai_sel, (size_t)input_len);
		return;
	}
	if (input_len <= 0)
		return;
	int n = input_len;
	do {
		n--;
	} while (n > 0 && ((unsigned char)input[n] & 0xC0) == 0x80);
	input[n] = 0;
	input_len = n;
	nv_cp_collapse(&ai_sel, (size_t)input_len);
}

static void input_insert_text(const char *s)
{
	kb_telex_end(&tl);
	if (!s || !*s)
		return;
	if (nv_cp_has_selection(&ai_sel)) {
		size_t len = (size_t)input_len;
		if (nv_cp_replace(&ai_sel, input, &len, sizeof(input),
				  s, strlen(s), 0) >= 0)
			input_len = (int)len;
	} else {
		while (*s && input_len < (int)sizeof(input) - 2)
			input[input_len++] = *s++;
		input[input_len] = 0;
	}
	ai_cp_mode = 0;
	nv_cp_toolbar_hide(&ai_cp_tb);
	nv_cp_collapse(&ai_sel, (size_t)input_len);
}

static void send_current(void)
{
	if (!A)
		return;
	if (ai_agent_is_busy(A))
		return;
	char *s = input;
	while (*s == ' ')
		s++;
	int n = (int)strlen(s);
	while (n > 0 && s[n - 1] == ' ')
		s[--n] = 0;
	if (n <= 0)
		return;
	kb_telex_end(&tl);
	if (ai_agent_start_turn(A, s) == 0) {
		input[0] = 0;
		input_len = 0;
		ai_cp_mode = 0;
		nv_cp_toolbar_hide(&ai_cp_tb);
		nv_cp_clear(&ai_sel);
		scroll_up = 0;
		follow_bottom = 1;
		kb_close();
	}
}

static void send_quick(const char *text)
{
	if (!A || ai_agent_is_busy(A))
		return;
	snprintf(input, sizeof(input), "%s", text);
	input_len = (int)strlen(input);
	ai_cp_mode = 0;
	nv_cp_toolbar_hide(&ai_cp_tb);
	nv_cp_collapse(&ai_sel, (size_t)input_len);
	send_current();
}

static void key_press(const struct kb_key *k)
{
	if (!k)
		return;
	switch (k->code) {
	case K_CHAR: {
		char c = k->label[0];
		if (kb_shift && c >= 'a' && c <= 'z') {
			c = (char)(c - 32);
			kb_shift = 0;
		}
		if (nv_cp_has_selection(&ai_sel))
			ai_input_drop_selection();
		if (kb_vi && c >= 'a' && c <= 'z') {
			kb_telex_key(&tl, input, &input_len, (int)sizeof(input), c);
		} else {
			kb_telex_end(&tl);
			input_addc(c);
		}
		nv_cp_collapse(&ai_sel, (size_t)input_len);
		break;
	}
	case K_SHIFT:
		kb_shift = !kb_shift;
		break;
	case K_BACK:
		if (nv_cp_has_selection(&ai_sel)) {
			ai_input_drop_selection();
		} else if (kb_vi) {
			kb_telex_backspace(&tl, input, &input_len,
					   (int)sizeof(input));
			nv_cp_collapse(&ai_sel, (size_t)input_len);
		} else {
			kb_telex_end(&tl);
			input_backspace();
		}
		break;
	case K_PAGE:
		kb_page = !kb_page;
		break;
	case K_LANG:
		kb_vi = !kb_vi;
		save_kb_vi();
		kb_telex_end(&tl);
		break;
	case K_SPACE:
		kb_telex_end(&tl);
		input_addc(' ');
		nv_cp_collapse(&ai_sel, (size_t)input_len);
		break;
	case K_ENTER:
		kb_telex_end(&tl);
		send_current();
		break;
	default:
		break;
	}
}

static int kb_tap(int x, int y)
{
	draw_kb_geom();
	if (!kb_open || y < kb_g.y)
		return 0;
	if (kb_clip_open) {
		int rows = kb_clip_rows(&kb_g);
		int r = kb_clip_tap(&kb_g, kb_clip_offset, x, y);
		if (r >= 0) {
			char payload[512];
			if (kb_clip_payload(r, payload, sizeof(payload)) == 0)
				input_insert_text(payload);
			kb_clip_open = 0;
		} else if (r == KB_CLIP_PREV) {
			kb_clip_offset = kb_clip_offset > rows ?
					 kb_clip_offset - rows : 0;
		} else if (r == KB_CLIP_NEXT) {
			if (kb_clip_offset + rows < kb_clip_total())
				kb_clip_offset += rows;
		} else if (r == KB_CLIP_CLOSE) {
			kb_clip_open = 0;
		}
		return 1;
	}
	int tool = kb_tool_hit(&kb_g, x, y);
	if (tool >= 0) {
		if (tool == 5) {
			kb_clip_open = 1;
			kb_clip_offset = 0;
		} else if (tool == 6) {
			int vr = kb_voice_toggle(KB_VOICE_SECS_DEFAULT);
			if (vr < 0)
				snprintf(kb_voice_status, sizeof(kb_voice_status),
					 "Thiếu nova-kb-voice hoặc không mở được mic");
			else if (vr == 1)
				snprintf(kb_voice_status, sizeof(kb_voice_status),
					 "Đang nghe… chạm mic để dừng");
		}
		return 1;
	}
	const struct kb_key *k = kb_hit(&kb_g, kb_page, x, y);
	if (k)
		key_press(k);
	return 1;
}

static void toggle_agent(void)
{
	if (!A)
		return;
	int v;
	pthread_mutex_lock(&A->mu);
	A->agent_mode = !A->agent_mode;
	v = A->agent_mode;
	pthread_mutex_unlock(&A->mu);
	FILE *f = fopen(AGENT_PATH, "w");
	if (f) {
		fprintf(f, "%d\n", v);
		fclose(f);
	}
}

static void clear_chat(void)
{
	if (!A)
		return;
	if (ai_agent_is_busy(A)) {
		ai_agent_abort(A);
		return;
	}
	ai_agent_clear_history(A);
	scroll_up = 0;
	follow_bottom = 1;
}

static void confirm_answer(int allow)
{
	if (!A)
		return;
	ai_agent_confirm(A, allow);
}

/* ---------- voice actions ---------- */

static int voice_send_text(const char *txt)
{
	if (!A || ai_agent_is_busy(A) || !txt || !*txt)
		return 0;
	snprintf(input, sizeof(input), "%s", txt);
	input_len = (int)strlen(input);
	ai_cp_mode = 0;
	nv_cp_toolbar_hide(&ai_cp_tb);
	nv_cp_collapse(&ai_sel, (size_t)input_len);
	kb_telex_end(&tl);
	if (ai_agent_start_turn(A, input) == 0) {
		input[0] = 0;
		input_len = 0;
		ai_cp_mode = 0;
		nv_cp_toolbar_hide(&ai_cp_tb);
		nv_cp_clear(&ai_sel);
		scroll_up = 0;
		follow_bottom = 1;
		kb_close();
		voice_reply_pending = 1;
		return 1;
	}
	return 0;
}

static void voice_mic_tap(void)
{
	if (!V)
		return;
	struct ai_voice_info vi;
	ai_voice_info_get(V, &vi);
	if (vi.state == AI_VOICE_LISTENING) {
		ai_voice_stop_recording(V);
	} else if (vi.state == AI_VOICE_TRANSCRIBING) {
		/* decoding takes a moment; ignore taps while it runs */
	} else if (vi.state == AI_VOICE_SPEAKING) {
		ai_voice_stop_speaking(V);
	} else {
		if (ai_agent_is_busy(A))
			return;
		if (kb_open)
			kb_close();
		ai_voice_start_recording(V, VOICE_REC_SECS);
	}
}

static void toggle_tts(void)
{
	if (!V)
		return;
	ai_voice_set_tts(V, !ai_voice_tts_on(V));
}

static const char *last_assistant_reply(void)
{
	for (int i = S.n - 1; i >= 0; i--) {
		if (S.m[i].role == AI_ROLE_ASSISTANT && S.m[i].text[0])
			return S.m[i].text;
	}
	return NULL;
}

/* keep spoken replies short: long tool output stays on screen */
static void voice_shorten_reply(const char *reply, char *out, int cap)
{
	int len = (int)strlen(reply);
	int nl = 0;
	for (const char *p = reply; *p; p++)
		if (*p == '\n')
			nl++;
	if (len > 420 || nl >= 4) {
		snprintf(out, (size_t)cap,
			 "Đã xong. Kết quả khá dài, mời bạn xem trên màn hình.");
		return;
	}
	snprintf(out, (size_t)cap, "%s", reply);
}

static void voice_tick(void)
{
	if (!V || !A)
		return;
	ai_voice_info_get(V, &VI);

	/* a turn started from voice finished -> speak the reply */
	if (voice_reply_pending && !ai_agent_is_busy(A)) {
		voice_reply_pending = 0;
		snapshot();
		if (VI.tts_on && S.turn_rc == 0) {
			const char *reply = last_assistant_reply();
			if (reply && reply[0]) {
				char sp[480];
				voice_shorten_reply(reply, sp, (int)sizeof(sp));
				ai_voice_speak(V, sp);
			}
		}
	}
	/* recognized utterance -> send it like a typed message */
	if (VI.ready) {
		char txt[AI_VOICE_TEXT_CAP];
		if (ai_voice_take_text(V, txt, sizeof(txt)) && txt[0]) {
			if (!voice_send_text(txt)) {
				snprintf(input, sizeof(input), "%s", txt);
				input_len = (int)strlen(input);
			}
			ai_voice_info_get(V, &VI);
		}
	}
}

static unsigned long long voice_sig(void)
{
	if (!V)
		return 0;
	struct ai_voice_info vi;
	ai_voice_info_get(V, &vi);
	unsigned long long h = (unsigned long long)vi.state * 131 +
			       (unsigned)vi.tts_on * 17 +
			       (unsigned)vi.ready * 19;
	if (vi.state == AI_VOICE_LISTENING)
		h = h * 31 + (unsigned long long)(vi.rec_ms / 100);
	for (const char *p = vi.msg; *p; p++)
		h = h * 33 + (unsigned char)*p;
	return h;
}

static void tap(int x, int y)
{
	int cp_act;
	if (ai_cliph.open) {
		int pick = -1;
		nv_cliph_tap(&ai_cliph, x, y, &pick);
		return;
	}
	draw_kb_geom();
	cp_act = nv_cp_toolbar_hit(&ai_cp_tb, x, y);
	if (cp_act) {
		ai_cp_apply(cp_act);
		return;
	}
	snapshot();
	if (nv_cp_has_selection(&ai_sel) || ai_cp_mode) {
		ai_cp_mode = 0;
		nv_cp_toolbar_hide(&ai_cp_tb);
		nv_cp_collapse(&ai_sel, (size_t)input_len);
	}
	if (kb_open && y >= kb_g.y) {
		kb_tap(x, y);
		return;
	}
	/* confirm sheet takes priority */
	if (is_confirm_pending()) {
		int sy = sheet_y();
		int sh = sheet_h();
		int sx = margin;
		int sw = W() - 2 * margin;
		int bh = dp(46);
		int bw = (sw - dp(36) - dp(12)) / 2;
		int by = sy + sh - dp(16) - bh;
		if (y >= sy && y < sy + sh) {
			if (y >= by && y < by + bh) {
				if (x >= sx + dp(18) && x < sx + dp(18) + bw)
					confirm_answer(0);
				else if (x >= sx + dp(18) + bw + dp(12) &&
					 x < sx + dp(18) + bw + dp(12) + bw)
					confirm_answer(1);
			}
			return;
		}
	}
	/* header */
	int y0 = sbh + dp(6);
	int bh = dp(36);
	if (y >= y0 && y < y0 + dp(56)) {
		if (x >= margin && x < margin + bh) {
			/* back: close keyboard, else scroll bottom, else exit */
			if (kb_open)
				kb_close();
			else if (scroll_up > 0) {
				scroll_up = 0;
				follow_bottom = 1;
			} else {
				running = 0;
			}
			return;
		}
		int pw = dp(70), ph = dp(30);
		int px = W() - margin - bh - dp(8) - pw;
		int py = y0 + dp(13);
		if (x >= px && x < px + pw && y >= py && y < py + ph) {
			toggle_agent();
			return;
		}
		/* speaker (TTS) toggle, left of the Agent pill */
		int vx = W() - margin - bh - dp(8) - pw - dp(8) - bh;
		if (x >= vx && x < vx + bh && y >= y0 + dp(10) &&
		    y < y0 + dp(10) + bh) {
			toggle_tts();
			return;
		}
		int cx = W() - margin - bh;
		if (x >= cx && x < cx + bh && y >= y0 + dp(10) &&
		    y < y0 + dp(10) + bh) {
			clear_chat();
			return;
		}
	}
	/* input bar */
	int top = input_bar_top();
	if (y >= top && y < top + input_bar_h()) {
		int btn_w = S.busy ? dp(72) : dp(64);
		int bx = W() - margin - btn_w;
		if (x >= bx && x < bx + btn_w) {
			if (S.busy)
				ai_agent_abort(A);
			else
				send_current();
			return;
		}
		int mb = dp(46);
		int mx = bx - dp(8) - mb;
		if (x >= mx && x < mx + mb) {
			voice_mic_tap();
			return;
		}
		kb_open_input();
		return;
	}
	/* welcome suggestion chips */
	if (S.n == 0 && !S.busy) {
		for (int i = 0; i < NCHIPS; i++) {
			int rx, ry, rw, rh;
			chip_rect(i, &rx, &ry, &rw, &rh);
			if (x >= rx && x < rx + rw && y >= ry && y < ry + rh) {
				send_quick(CHIPS[i]);
				return;
			}
		}
	}
}

static void scroll_by(int dy)
{
	scroll_up += dy;
	if (scroll_up < 0)
		scroll_up = 0;
	follow_bottom = (scroll_up == 0);
}

static void suspend_app(const char *dest)
{
	if (!strcmp(dest, "control"))
		nv_save_backdrop();
	FILE *f = fopen("/opt/state/after_app", "w");
	if (f) {
		fprintf(f, "%s\n", dest);
		fclose(f);
	}
	sync();
	nv_ui_release();
	raise(SIGSTOP);
	for (int i = 0; i < 60; i++) {
		if (nv_ui_init() == 0)
			break;
		usleep(100 * 1000);
		if (i == 59)
			_exit(1);
	}
	ui_u = (nv_fb()->w < nv_fb()->h ? nv_fb()->w : nv_fb()->h) / 360;
	if (ui_u < 1)
		ui_u = 1;
	margin = dp(16);
	sbh = nv_status_height();
	if (sbh < dp(20))
		sbh = dp(24);
	gbot = nv_gesture_strip_height();
	if (gbot < dp(24))
		gbot = dp(24);
	if (gbot > dp(84))
		gbot = dp(84);
	nv_drain_input();
	draw();
}

static void gesture(int kind)
{
	switch (kind) {
	case NV_GESTURE_NOTIF:
		suspend_app("control");
		break;
	case NV_GESTURE_HOME:
		suspend_app("home");
		break;
	case NV_GESTURE_RECENTS:
		suspend_app("recents");
		break;
	case NV_GESTURE_BACK:
		if (is_confirm_pending()) {
			confirm_answer(0);
		} else if (kb_open) {
			kb_close();
		} else if (scroll_up > 0) {
			scroll_up = 0;
			follow_bottom = 1;
		} else {
			running = 0;
		}
		break;
	case NV_GESTURE_PAGE_PREV:
	case NV_GESTURE_SCROLL_DOWN:
		scroll_by(g_view_h / 2 > dp(120) ? g_view_h / 2 : dp(120));
		break;
	case NV_GESTURE_PAGE_NEXT:
	case NV_GESTURE_SCROLL_UP:
		scroll_by(-(g_view_h / 2 > dp(120) ? g_view_h / 2 : dp(120)));
		break;
	default:
		break;
	}
}

/* ---------- debug channel (same shape as nova-files/calendar) ---------- */
static void debug_frame(void)
{
	if (access(DBG_DIR "/want_frame", F_OK) != 0)
		return;
	unlink(DBG_DIR "/want_frame");
	const struct nv_fb *f = nv_fb();
	FILE *fp = fopen(DBG_DIR "/frame.ppm", "wb");
	if (!fp)
		return;
	fprintf(fp, "P6\n%d %d\n255\n", f->w, f->h);
	const uint8_t *base = (f->dbl && f->mem2) ? f->mem2 : f->mem;
	for (int y = 0; y < f->h; y++) {
		if (f->rgb565) {
			const uint16_t *row = (const uint16_t *)(base +
					(size_t)y * f->stride);
			for (int x = 0; x < f->w; x++) {
				uint16_t v = row[x];
				unsigned char p[3] = {
					(unsigned char)(((v >> 11) & 0x1f) * 255 / 31),
					(unsigned char)(((v >> 5) & 0x3f) * 255 / 63),
					(unsigned char)((v & 0x1f) * 255 / 31) };
				fwrite(p, 1, 3, fp);
			}
		} else {
			const uint32_t *row = (const uint32_t *)(base +
					(size_t)y * (size_t)f->stride);
			for (int x = 0; x < f->w; x++) {
				uint32_t v = row[x];
				unsigned char p[3] = {
					(unsigned char)(v >> 16),
					(unsigned char)(v >> 8),
					(unsigned char)v };
				fwrite(p, 1, 3, fp);
			}
		}
	}
	fclose(fp);
}

static void debug_cmd(void)
{
	FILE *f = fopen(DBG_DIR "/appcmd", "r");
	if (!f)
		return;
	char buf[1024];
	if (fgets(buf, sizeof(buf), f)) {
		char *nl = strchr(buf, '\n');
		if (nl)
			*nl = 0;
		char *cr = strchr(buf, '\r');
		if (cr)
			*cr = 0;
		fclose(f);
		unlink(DBG_DIR "/appcmd");
		int x, y, dy;
		if (sscanf(buf, "tap %d %d", &x, &y) == 2) {
			tap(x, y);
			draw();
		} else if (sscanf(buf, "scroll %d", &dy) == 1) {
			scroll_by(dy);
			draw();
		} else if (!strncmp(buf, "type ", 5)) {
			input_insert_text(buf + 5);
			kb_open_input();
			draw();
		} else if (sscanf(buf, "cplong %d %d", &x, &y) == 2) {
			ai_cp_long(x, y);
			drag_last = -1;
			draw();
		} else if (sscanf(buf, "cpmove %d %d", &x, &y) == 2) {
			ai_cp_move(x, y);
			draw();
		} else if (!strcmp(buf, "cpdrop")) {
			ai_cp_drop();
			draw();
		} else if (!strncmp(buf, "cpact ", 6)) {
			ai_cp_action_name(buf + 6);
			draw();
		} else if (!strcmp(buf, "cpdump")) {
			ai_cp_dump();
		} else if (!strcmp(buf, "send")) {
			send_current();
			draw();
		} else if (!strcmp(buf, "dump")) {
			FILE *o = fopen(DBG_DIR "/dump.txt", "w");
			if (o) {
				fprintf(o, "busy=%d phase=%s rc=%d attempts=%d agent=%d prompt_tools=%d mcp=%d confirm=%d\n",
					S.busy, ai_agent_phase_name(S.phase),
					S.turn_rc, S.attempts, S.agent_mode,
					S.prompt_tools, S.mcp_online,
					S.pending_confirm);
				fprintf(o, "status=%s\n", S.status);
				if (S.error[0])
					fprintf(o, "error=%s\n", S.error);
				fprintf(o, "input=%s\n", input);
				struct ai_voice_info vi;
				ai_voice_info_get(V, &vi);
				fprintf(o, "voice=state=%d tts=%d ready=%d rec_ms=%d msg=%s\n",
					vi.state, vi.tts_on, vi.ready,
					vi.rec_ms, vi.msg);
				if (vi.text[0])
					fprintf(o, "voice_text=%s\n", vi.text);
				fprintf(o, "msgs=%d\n", S.n);
				for (int i = 0; i < S.n; i++) {
					struct snap_msg *m = &S.m[i];
					const char *role =
						m->role == AI_ROLE_USER ? "user" :
						m->role == AI_ROLE_ASSISTANT ? "assistant" :
						m->role == AI_ROLE_TOOL ? "tool" :
						"hidden";
					fprintf(o, "[%d] %s", i, role);
					if (m->role == AI_ROLE_TOOL)
						fprintf(o, " tool=%s state=%d mcp=%d ms=%d args=%s",
							m->tool, m->tstate,
							m->via_mcp, m->tool_ms,
							m->args);
					fprintf(o, " (%d) %s\n---\n", m->len,
						m->text);
				}
				fclose(o);
			}
		} else if (!strncmp(buf, "voice", 5) &&
			   (buf[5] == 0 || buf[5] == ' ')) {
			const char *arg = buf + 5;
			while (*arg == ' ')
				arg++;
			if (!strcmp(arg, "start")) {
				voice_mic_tap();
			} else if (!strcmp(arg, "stop")) {
				ai_voice_stop_recording(V);
			} else if (!strcmp(arg, "cancel")) {
				ai_voice_cancel(V);
				voice_reply_pending = 0;
			} else if (!strcmp(arg, "tts on")) {
				ai_voice_set_tts(V, 1);
			} else if (!strcmp(arg, "tts off")) {
				ai_voice_set_tts(V, 0);
			} else if (!strncmp(arg, "say ", 4)) {
				ai_voice_speak(V, arg + 4);
			} else if (!strncmp(arg, "send ", 5)) {
				if (!voice_send_text(arg + 5)) {
					snprintf(input, sizeof(input), "%s",
						 arg + 5);
					input_len = (int)strlen(input);
				}
			}
			draw();
		} else if (!strcmp(buf, "quit")) {
			running = 0;
		}
		return;
	}
	fclose(f);
}

static unsigned long long state_sig(void)
{
	unsigned long long h = (unsigned long long)S.n * 1315423911u +
			       (unsigned)S.busy * 7 + (unsigned)S.phase * 13 +
			       (unsigned)S.pending_confirm * 17 +
			       (unsigned)S.stream_len * 19 +
			       (unsigned)S.agent_mode * 23 +
			       (unsigned)S.attempts * 29;
	for (int i = 0; i < S.n; i++)
		h = h * 33 + S.m[i].hash + (unsigned)S.m[i].tstate * 5 +
		    (unsigned)S.m[i].len;
	for (const char *p = S.status; *p; p++)
		h = h * 33 + (unsigned char)*p;
	for (const char *p = S.stream_text; *p; p++)
		h = h * 33 + (unsigned char)*p;
	for (const char *p = S.error; *p; p++)
		h = h * 33 + (unsigned char)*p;
	return h;
}

static unsigned long long full_sig(void)
{
	return state_sig() ^ (voice_sig() * 0x9e3779b1ULL);
}

static int kb_voice_poll_ui(void)
{
	int changed = 0;
	char msg[180];
	int vs = kb_voice_ui_state(msg, sizeof(msg));
	if (vs != kb_voice_last) {
		kb_voice_last = vs;
		changed = 1;
		if (vs == KB_VOICE_LISTENING ||
		    vs == KB_VOICE_TRANSCRIBING)
			snprintf(kb_voice_status, sizeof(kb_voice_status),
				 "%s", msg[0] ? msg : "Đang nghe…");
		else if (vs == KB_VOICE_IDLE)
			kb_voice_status[0] = 0;
	}
	char text[512], err[160];
	int vr = kb_voice_poll(text, sizeof(text), err, sizeof(err));
	if (vr == 1) {
		kb_telex_end(&tl);
		input_insert_text(text);
		kb_voice_status[0] = 0;
		changed = 1;
	} else if (vr < 0) {
		snprintf(kb_voice_status, sizeof(kb_voice_status), "%s",
			 err[0] ? err : "Không nhận dạng được giọng nói.");
		changed = 1;
	}
	return changed;
}

int main(void)
{
	signal(SIGPIPE, SIG_IGN);
	if (nv_ui_init() < 0)
		return 1;
	ui_u = (nv_fb()->w < nv_fb()->h ? nv_fb()->w : nv_fb()->h) / 360;
	if (ui_u < 1)
		ui_u = 1;
	margin = dp(16);
	sbh = nv_status_height();
	if (sbh < dp(20))
		sbh = dp(24);
	gbot = nv_gesture_strip_height();
	if (gbot < dp(24))
		gbot = dp(24);
	if (gbot > dp(84))
		gbot = dp(84);
	nv_splash_draw("Nova AI", "Đang khởi tạo trợ lý...", 0, 15);

	kb_vi = nv_read_int(KB_VI_PATH, 1);
	A = ai_agent_new();
	if (!A)
		return 1;
	V = ai_voice_new();        /* optional: app still runs without voice */
	snapshot();
	unsigned long long drawn_sig = ~0ULL;
	draw();
	drawn_sig = full_sig();
	long long last_draw_ms = now_ms();
	long long last_elapsed_s = -1;

	while (running) {
		int x = 0, y = 0;
		int ev = nv_poll(&x, &y);
		if (ev == NV_EV_TAP) {
			drag_last = -1;
			tap(x, y);
			if (running) {
				draw();
				drawn_sig = full_sig();
				last_draw_ms = now_ms();
			}
		} else if (ev == NV_EV_LONG) {
			drag_last = -1;
			ai_cp_long(x, y);
			draw();
			drawn_sig = full_sig();
			last_draw_ms = now_ms();
		} else if (ev == NV_EV_DRAG) {
			if (ai_sel.dragging) {
				ai_cp_move(x, y);
				draw();
				drawn_sig = full_sig();
				last_draw_ms = now_ms();
			} else if (drag_last >= 0) {
				int dy = y - drag_last;
				scroll_by(dy);
				draw();
				drawn_sig = full_sig();
				last_draw_ms = now_ms();
			}
			drag_last = y;
		} else if (ev == NV_EV_DROP) {
			if (ai_sel.dragging) {
				ai_cp_drop();
				draw();
				drawn_sig = full_sig();
				last_draw_ms = now_ms();
			}
			drag_last = -1;
		} else if (ev == NV_EV_GESTURE) {
			drag_last = -1;
			gesture(nv_gesture_kind());
			if (running) {
				draw();
				drawn_sig = full_sig();
				last_draw_ms = now_ms();
			}
		} else if (ev == NV_EV_KEY && x == 116) {
			running = 0;
		} else {
			debug_cmd();
			if (!running)
				break;
			debug_frame();
			voice_tick();
			if (kb_voice_poll_ui()) {
				draw();
				drawn_sig = full_sig();
				last_draw_ms = now_ms();
			}
			/* a copy/cut/paste request from anywhere in the OS */
			int rq = nv_clip_take_request();
			if (rq) {
				ai_cp_apply(rq);
				draw();
				drawn_sig = full_sig();
				last_draw_ms = now_ms();
			}
			long long now = now_ms();
			snapshot();
			unsigned long long sig = full_sig();
			long long el = (now - S.turn_start_ms) / 1000;
			int redraw = sig != drawn_sig;
			if ((S.busy || VI.state != AI_VOICE_IDLE) &&
			    (now - last_draw_ms >= 300 || el != last_elapsed_s)) {
				redraw = 1;
				last_elapsed_s = el;
			}
			if (redraw) {
				draw();
				drawn_sig = full_sig();
				last_draw_ms = now;
			} else {
				nv_wait(S.busy || VI.state != AI_VOICE_IDLE ? 60 : 120);
			}
		}
	}
	if (V) {
		ai_voice_free(V);
		V = NULL;
	}
	if (A) {
		if (ai_agent_is_busy(A))
			ai_agent_abort(A);
		usleep(100 * 1000);
		ai_agent_free(A);
	}
	return 0;
}
