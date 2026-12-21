/* ai_agent.c - see ai_agent.h */
#define _GNU_SOURCE

#include "ai_agent.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "ai_http.h"
#include "ai_intent.h"
#include "ai_mcp.h"
#include "ai_parse.h"

#define LOCK(a) pthread_mutex_lock(&(a)->mu)
#define UNLOCK(a) pthread_mutex_unlock(&(a)->mu)

#define PROMPT_CHAR_BUDGET 3200
#define TOOL_RESULT_CAP    4000
#define PROMPT_TOOL_CAP    520
#define PROMPT_ASSIST_CAP  900
#define CHAT_ATTEMPTS      3

static const char *AI_INSTR =
	"Công cụ: battery, device_info, wifi_status, bluetooth_status, usb_devices, "
	"apps, datetime, iot_devices, list_dir{path}, read_file{path}, "
	"write_file{path,content}, exec{command}, settings{action,key,value}.\n"
	"Bạn là Nova AI, trợ lý chạy nội bộ trên NovaLinux. Trả lời ngắn gọn bằng tiếng Việt.\n"
	"Khi cần dữ liệu thiết bị hoặc thao tác: chỉ viết một dòng [CALL tên_công_cụ {json}] "
	"rồi dừng, không giải thích thêm. Sau khi nhận \"Kết quả công cụ\", hãy trả lời người dùng.";

static const char *FALLBACK_REPLY =
	"Xin lỗi, mô hình AI cục bộ chưa trả lời được câu hỏi này. "
	"Bạn thử hỏi ngắn gọn hơn, hoặc hỏi về thiết bị (pin, Wi-Fi, tệp, cài đặt, ứng dụng…).";

static long long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void trim_inplace(char *s)
{
	if (!s)
		return;
	size_t n = strlen(s);
	while (n > 0 && isspace((unsigned char)s[n - 1]))
		s[--n] = 0;
	size_t i = 0;
	while (s[i] && isspace((unsigned char)s[i]))
		i++;
	if (i)
		memmove(s, s + i, n - i + 1);
}

/* read first line of a small state file; returns trimmed length or -1 */
static int read_state_file(const char *path, char *out, size_t cap)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return -1;
	if (!fgets(out, (int)cap, f)) {
		fclose(f);
		out[0] = 0;
		return 0;
	}
	fclose(f);
	trim_inplace(out);
	return (int)strlen(out);
}

static int parse_bool(const char *s)
{
	if (!s || !*s)
		return 0;
	if (!strcmp(s, "1") || !strcmp(s, "true") || !strcmp(s, "on") ||
	    !strcmp(s, "yes"))
		return 1;
	return atoi(s) != 0;
}

static void set_error(struct ai_agent *a, const char *fmt, ...)
{
	LOCK(a);
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(a->error, sizeof(a->error), fmt, ap);
	va_end(ap);
	snprintf(a->status, sizeof(a->status), "%s", a->error);
	a->phase = AI_PHASE_ERROR;
	UNLOCK(a);
}

static void log_line(struct ai_agent *a, const char *fmt, ...)
{
	if (!a->log_cb)
		return;
	char line[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	a->log_cb(a, line);
}

static int is_aborted(struct ai_agent *a)
{
	LOCK(a);
	int r = a->abort_req;
	UNLOCK(a);
	return r;
}

static int abort_cb(void *ud)
{
	return is_aborted((struct ai_agent *)ud);
}

static void free_msg(struct ai_msg *m)
{
	free(m->text);
	free(m->args);
	m->text = NULL;
	m->args = NULL;
}

/* ---------- settings ---------- */

static void strip_endpoint(char *s)
{
	/* allow "http://host:port/path" or "host:port" */
	if (!strncmp(s, "http://", 7))
		memmove(s, s + 7, strlen(s + 7) + 1);
	char *slash = strchr(s, '/');
	if (slash)
		*slash = 0;
	trim_inplace(s);
}

void ai_agent_load_settings(struct ai_agent *a)
{
	char buf[128];
	const char *env;

	env = getenv("NOVA_AI_ENDPOINT");
	if (env && *env) {
		snprintf(buf, sizeof(buf), "%s", env);
	} else if (read_state_file("/opt/state/ai_endpoint", buf, sizeof(buf)) <= 0) {
		snprintf(buf, sizeof(buf), "127.0.0.1:8080");
	}
	strip_endpoint(buf);
	if (buf[0]) {
		LOCK(a);
		snprintf(a->endpoint, sizeof(a->endpoint), "%s", buf);
		UNLOCK(a);
	}

	env = getenv("NOVA_MCP_ENDPOINT");
	if (env && *env) {
		snprintf(buf, sizeof(buf), "%s", env);
	} else if (read_state_file("/opt/state/mcp_endpoint", buf, sizeof(buf)) <= 0) {
		snprintf(buf, sizeof(buf), "127.0.0.1:7331");
	}
	strip_endpoint(buf);
	if (buf[0]) {
		LOCK(a);
		snprintf(a->mcp_endpoint, sizeof(a->mcp_endpoint), "%s", buf);
		UNLOCK(a);
	}

	env = getenv("NOVA_AI_TOOL_MODE");
	if (env && *env) {
		snprintf(buf, sizeof(buf), "%s", env);
	} else if (read_state_file("/opt/state/ai_tool_mode", buf, sizeof(buf)) <= 0) {
		buf[0] = 0;
	}
	int mode = -1;
	if (!strcmp(buf, "mcp"))
		mode = AI_TOOL_MODE_MCP;
	else if (!strcmp(buf, "local"))
		mode = AI_TOOL_MODE_LOCAL;
	else if (!strcmp(buf, "auto"))
		mode = AI_TOOL_MODE_AUTO;
	if (mode >= 0) {
		LOCK(a);
		a->tool_mode = mode;
		UNLOCK(a);
	}

	if (read_state_file("/opt/state/ai_max_tokens", buf, sizeof(buf)) > 0) {
		int v = atoi(buf);
		if (v < 32)
			v = 32;
		if (v > 1024)
			v = 1024;
		LOCK(a);
		a->max_tokens = v;
		UNLOCK(a);
	}
	env = getenv("NOVA_AI_MAX_TOKENS");
	if (env && *env) {
		int v = atoi(env);
		if (v >= 32 && v <= 1024) {
			LOCK(a);
			a->max_tokens = v;
			UNLOCK(a);
		}
	}
	env = getenv("NOVA_AI_MAX_ITERS");
	if (env && *env) {
		int v = atoi(env);
		if (v >= 0 && v <= 8) {
			LOCK(a);
			a->max_iters = v;
			UNLOCK(a);
		}
	}
	env = getenv("NOVA_AI_AUTOSTART");
	if (env && *env) {
		LOCK(a);
		a->auto_start = atoi(env) != 0;
		UNLOCK(a);
	}

	if (read_state_file("/opt/state/ai_agent", buf, sizeof(buf)) > 0) {
		LOCK(a);
		a->agent_mode = parse_bool(buf);
		UNLOCK(a);
	}
	env = getenv("NOVA_AI_AGENT");
	if (env && *env) {
		LOCK(a);
		a->agent_mode = parse_bool(env);
		UNLOCK(a);
	}
	if (read_state_file("/opt/state/ai_prompt_tools", buf, sizeof(buf)) > 0) {
		LOCK(a);
		a->prompt_tools = parse_bool(buf);
		UNLOCK(a);
	}
	env = getenv("NOVA_AI_PROMPT_TOOLS");
	if (env && *env) {
		LOCK(a);
		a->prompt_tools = parse_bool(env);
		UNLOCK(a);
	}
}

/* ---------- history ---------- */

static int commit_msg(struct ai_agent *a, int role, const char *text,
		      const char *tool, const char *args)
{
	LOCK(a);
	if (a->nmsgs >= AI_AGENT_MAX_MSGS) {
		/* drop the oldest non-anchor message */
		free_msg(&a->msgs[1]);
		if (a->nmsgs > 2)
			memmove(&a->msgs[1], &a->msgs[2],
				sizeof(struct ai_msg) * (size_t)(a->nmsgs - 2));
		a->nmsgs--;
	}
	int idx = a->nmsgs++;
	struct ai_msg *m = &a->msgs[idx];
	memset(m, 0, sizeof(*m));
	m->role = role;
	m->text = strdup(text ? text : "");
	if (!m->text)
		m->text = strdup("");
	if (tool)
		snprintf(m->tool, sizeof(m->tool), "%s", tool);
	m->args = args ? strdup(args) : NULL;
	m->tstate = AI_TS_NONE;
	UNLOCK(a);
	return idx;
}

/* index of the most recent AI_ROLE_USER message, or -1 (mu held) */
static int last_user_index(struct ai_agent *a)
{
	for (int i = a->nmsgs - 1; i >= 0; i--)
		if (a->msgs[i].role == AI_ROLE_USER)
			return i;
	return -1;
}

/* first TOOL message after the latest question, or -1 (mu held) */
static int first_tool_after_last_user(struct ai_agent *a)
{
	int lu = last_user_index(a);
	if (lu < 0)
		return -1;
	for (int i = lu + 1; i < a->nmsgs; i++)
		if (a->msgs[i].role == AI_ROLE_TOOL)
			return i;
	return -1;
}

/* ---------- prompt ---------- */

static size_t text_len(const char *s)
{
	return s ? strlen(s) : 0;
}

static void emit_msg(struct aj_buf *b, int *first, const char *role,
		     const char *content, size_t clen)
{
	if (!*first)
		aj_b_putc(b, ',');
	*first = 0;
	aj_b_puts(b, "{\"role\":\"");
	aj_b_puts(b, role);
	aj_b_puts(b, "\",\"content\":");
	aj_b_jstrn(b, content, clen);
	aj_b_putc(b, '}');
}

static void append_tool_line(struct aj_buf *c, const struct ai_msg *t)
{
	aj_b_puts(c, "\n- ");
	aj_b_puts(c, t->tool);
	if (t->args && t->args[0] && strcmp(t->args, "{}")) {
		aj_b_putc(c, '(');
		size_t al = strlen(t->args);
		aj_b_putn(c, t->args, al < 160 ? al : 160);
		aj_b_putc(c, ')');
	}
	aj_b_puts(c, ": ");
	if (t->tstate == AI_TS_DENIED) {
		aj_b_puts(c, "Người dùng đã từ chối chạy công cụ này.");
	} else {
		const char *tx = t->text ? t->text : "";
		size_t tl = strlen(tx);
		if (tl > PROMPT_TOOL_CAP) {
			aj_b_putn(c, tx, PROMPT_TOOL_CAP);
			aj_b_puts(c, "…(đã lược bớt)");
		} else {
			aj_b_putn(c, tx, tl);
		}
	}
}

/* Build the chat request body from the history (mu held).
 *
 * Default (plain) mode sends only the current question, wrapped in one of
 * the prompt styles verified to work with the small Q2_K device model,
 * plus an optional tool-result user turn when the model itself emitted a
 * [CALL ...] marker.  Multi-turn history / instructions are only sent when
 * `prompt_tools` is enabled (capable endpoint relay). */
static void build_body(struct ai_agent *a, struct aj_buf *b, int style,
		       int temp_x100)
{
	aj_b_clear(b);
	aj_b_printf(b, "{\"model\":\"nova\",\"stream\":true,\"max_tokens\":%d,"
		       "\"temperature\":%.2f,\"top_p\":0.9,\"repeat_penalty\":1.08,"
		       "\"cache_prompt\":true,"
		       "\"chat_template_kwargs\":{\"enable_thinking\":false},"
		       "\"messages\":[",
		   a->max_tokens, temp_x100 / 100.0);

	int n = a->nmsgs;
	int first = 1;
	if (n == 0) {
		aj_b_puts(b, "]}");
		return;
	}

	if (!a->prompt_tools) {
		int lu = last_user_index(a);
		if (lu >= 0) {
			struct aj_buf c;
			aj_b_init(&c);
			const char *q = a->msgs[lu].text ? a->msgs[lu].text : "";
			if (style == 1) {
				aj_b_puts(&c, "Trả lời ngắn gọn bằng tiếng Việt. "
					  "Bạn là Nova AI, trợ lý NovaLinux. ");
				aj_b_puts(&c, q);
			} else if (style == 2) {
				aj_b_puts(&c, q);
			} else {
				aj_b_puts(&c, q);
				aj_b_puts(&c, " Trả lời ngắn gọn bằng tiếng Việt.");
			}
			emit_msg(b, &first, "user", c.s ? c.s : "", c.len);
			aj_b_free(&c);
		}
		struct aj_buf t;
		aj_b_init(&t);
		int any = 0;
		for (int i = lu + 1; i < n; i++) {
			struct ai_msg *m = &a->msgs[i];
			if (m->role != AI_ROLE_TOOL)
				continue;
			if (m->tstate == AI_TS_PENDING ||
			    m->tstate == AI_TS_RUNNING ||
			    m->tstate == AI_TS_NONE)
				continue;
			if (!any)
				aj_b_puts(&t, "Kết quả công cụ:");
			append_tool_line(&t, m);
			any = 1;
		}
		if (any) {
			aj_b_puts(&t, "\nHãy trả lời người dùng ngắn gọn dựa trên kết quả trên.");
			emit_msg(b, &first, "user", t.s ? t.s : "", t.len);
		}
		aj_b_free(&t);
		aj_b_puts(b, "]}");
		return;
	}

	/* prompt_tools mode: instructions anchor + capped multi-turn history */
	int start = 1;
	long total = 0;
	for (int i = 0; i < n; i++)
		total += (long)text_len(a->msgs[i].text) + 48;
	while (total > PROMPT_CHAR_BUDGET && start < n - 1) {
		total -= (long)text_len(a->msgs[start].text) + 48;
		start++;
	}

	{
		struct aj_buf c;
		aj_b_init(&c);
		aj_b_puts(&c, AI_INSTR);
		if (a->msgs[0].role == AI_ROLE_USER && text_len(a->msgs[0].text)) {
			aj_b_puts(&c, "\n\nCâu hỏi: ");
			aj_b_putn(&c, a->msgs[0].text,
				  text_len(a->msgs[0].text) < 1200 ?
				  text_len(a->msgs[0].text) : 1200);
		}
		emit_msg(b, &first, "user", c.s ? c.s : "", c.len);
		aj_b_free(&c);
	}

	for (int i = start; i < n;) {
		struct ai_msg *m = &a->msgs[i];
		if (m->role == AI_ROLE_TOOL) {
			/* merge a run of tool results into one user turn */
			struct aj_buf c;
			aj_b_init(&c);
			aj_b_puts(&c, "Kết quả công cụ:");
			int any = 0;
			while (i < n && a->msgs[i].role == AI_ROLE_TOOL) {
				struct ai_msg *t = &a->msgs[i];
				i++;
				if (t->tstate == AI_TS_PENDING ||
				    t->tstate == AI_TS_RUNNING ||
				    t->tstate == AI_TS_NONE)
					continue;
				append_tool_line(&c, t);
				any = 1;
			}
			if (any) {
				aj_b_puts(&c, "\nHãy trả lời người dùng ngắn gọn dựa trên kết quả trên.");
				emit_msg(b, &first, "user", c.s ? c.s : "", c.len);
			}
			aj_b_free(&c);
			continue;
		}
		i++;
		if (m->role == AI_ROLE_HIDDEN || !text_len(m->text))
			continue;
		size_t tl = strlen(m->text);
		if (m->role == AI_ROLE_ASSISTANT && tl > PROMPT_ASSIST_CAP) {
			struct aj_buf c;
			aj_b_init(&c);
			aj_b_putn(&c, m->text, PROMPT_ASSIST_CAP);
			aj_b_puts(&c, "…");
			emit_msg(b, &first, "assistant", c.s ? c.s : "", c.len);
			aj_b_free(&c);
		} else {
			emit_msg(b, &first,
				 m->role == AI_ROLE_ASSISTANT ? "assistant" : "user",
				 m->text, tl);
		}
	}
	aj_b_puts(b, "]}");
}

/* ---------- reply quality filter ---------- */

static int has_letter(const char *s)
{
	for (const unsigned char *p = (const unsigned char *)s; *p; p++)
		if (isalpha(*p) || *p >= 0x80)
			return 1;
	return 0;
}

/* ASCII case-insensitive substring search */
static int ci_has(const char *hay, const char *needle)
{
	size_t nl = strlen(needle);
	if (!nl)
		return 1;
	for (const char *p = hay; *p; p++) {
		size_t i = 0;
		while (i < nl && p[i] &&
		       tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i]))
			i++;
		if (i == nl)
			return 1;
	}
	return 0;
}

struct wtok {
	short off;
	short len;
};

static int split_words(const char *s, struct wtok *tk, int max)
{
	int n = 0;
	const char *p = s;
	while (*p && n < max) {
		while (*p == ' ')
			p++;
		if (!*p)
			break;
		const char *st = p;
		while (*p && *p != ' ')
			p++;
		tk[n].off = (short)(st - s);
		tk[n].len = (short)(p - st);
		n++;
	}
	return n;
}

static int same_ngram(const char *s, const struct wtok *tk, int a, int b, int k)
{
	for (int i = 0; i < k; i++) {
		if (tk[a + i].len != tk[b + i].len)
			return 0;
		if (memcmp(s + tk[a + i].off, s + tk[b + i].off,
			   (size_t)tk[a + i].len))
			return 0;
	}
	return 1;
}

/* Reject empty / degenerate replies from the small device model: thinking
 * leaks ("Thinking", "</..."), prompt echoes, repeated shingles, no letters. */
static int reply_is_good(const char *question, const char *reply)
{
	if (!reply)
		return 0;
	char t[AI_AGENT_TEXT_CAP];
	snprintf(t, sizeof(t), "%s", reply);
	trim_inplace(t);
	if (strlen(t) < 2)
		return 0;
	if (!has_letter(t))
		return 0;
	if (ci_has(t, "think") || strstr(t, "</") || strstr(t, "<|") ||
	    strstr(t, "##"))
		return 0;

	char fq[1024], ft[1024];
	ai_text_fold(question ? question : "", fq, sizeof(fq));
	ai_text_fold(t, ft, sizeof(ft));
	if (!ft[0])
		return 0;
	if (fq[0] && !strcmp(ft, fq))
		return 0;
	/* echoed prompt instructions (not present in the question itself) */
	if (!strstr(fq, "tra loi ngan gon") && strstr(ft, "tra loi ngan gon"))
		return 0;
	if (!strstr(fq, "tro ly novalinux") && strstr(ft, "tro ly novalinux"))
		return 0;
	if (!strstr(fq, "ket qua cong cu") && strstr(ft, "ket qua cong cu"))
		return 0;

	struct wtok tk[160];
	int nw = split_words(ft, tk, 160);
	if (nw >= 8) {
		/* the same word 5+ times in a row */
		for (int i = 0; i + 4 < nw; i++) {
			int same = 1;
			for (int j = 1; j < 5; j++)
				if (!same_ngram(ft, tk, i, i + j, 1)) {
					same = 0;
					break;
				}
			if (same)
				return 0;
		}
		/* a 4-word shingle repeating 3+ times */
		for (int i = 0; i + 3 < nw; i++) {
			int cnt = 1;
			for (int j = i + 1; j + 3 < nw; j++)
				if (same_ngram(ft, tk, i, j, 4))
					cnt++;
			if (cnt >= 3)
				return 0;
		}
		/* nearly no vocabulary variety */
		if (nw >= 16) {
			int uniq = 0;
			for (int i = 0; i < nw; i++) {
				int seen = 0;
				for (int j = 0; j < i; j++)
					if (same_ngram(ft, tk, i, j, 1)) {
						seen = 1;
						break;
					}
				if (!seen)
					uniq++;
			}
			if (uniq * 4 < nw)
				return 0;
		}
	}
	return 1;
}

/* ---------- model server ---------- */

static int check_health(const char *ep, int *loading)
{
	char url[200];
	snprintf(url, sizeof(url), "http://%s/health", ep);
	struct ah_resp r;
	if (ah_get(url, &r, 1500) != 0) {
		if (loading)
			*loading = 0;
		return 0;
	}
	int ok = r.status == 200;
	if (loading)
		*loading = r.status == 503;
	ah_resp_free(&r);
	return ok;
}

static int find_model(char *out, size_t cap)
{
	DIR *d = opendir("/opt/model");
	if (!d)
		return -1;
	char best[512] = "";
	struct dirent *e;
	while ((e = readdir(d))) {
		size_t n = strlen(e->d_name);
		if (n < 6 || strcmp(e->d_name + n - 5, ".gguf"))
			continue;
		if (strstr(e->d_name, "mmproj"))
			continue;
		if (!best[0] || strcmp(e->d_name, best) < 0)
			snprintf(best, sizeof(best), "%s", e->d_name);
	}
	closedir(d);
	if (!best[0])
		return -1;
	snprintf(out, cap, "/opt/model/%s", best);
	return 0;
}

/* Make sure the local llama-server answers; spawn it on demand.
 * Returns 0 ready, -1 error, -2 aborted. */
static int ensure_llm(struct ai_agent *a)
{
	int loading = 0;
	if (check_health(a->endpoint, &loading))
		return 0;

	char ul[200];
	snprintf(ul, sizeof(ul), "http://%s/", a->endpoint);
	struct ah_url u;
	if (ah_parse_url(ul, &u) != 0) {
		set_error(a, "Địa chỉ mô hình không hợp lệ: %s", a->endpoint);
		return -1;
	}
	int local = !strcmp(u.host, "127.0.0.1") || !strcmp(u.host, "localhost");
	if (!local || !a->auto_start) {
		set_error(a, "Không kết nối được mô hình %s. Hãy bật máy chủ AI (llama-server).",
			  a->endpoint);
		return -1;
	}

	long long t0 = now_ms();
	if (!loading) {
		const char *bin = NULL;
		if (access("/usr/bin/llama-server", X_OK) == 0)
			bin = "/usr/bin/llama-server";
		else if (access("/opt/llama/llama-server", X_OK) == 0)
			bin = "/opt/llama/llama-server";
		if (!bin) {
			set_error(a, "Không tìm thấy llama-server (/usr/bin/llama-server hoặc /opt/llama/llama-server).");
			return -1;
		}
		char model[560];
		if (find_model(model, sizeof(model)) != 0) {
			set_error(a, "Không tìm thấy model GGUF trong /opt/model.");
			return -1;
		}
		char ports[16];
		snprintf(ports, sizeof(ports), "%d", u.port);
		char *argv[] = {
			(char *)bin, "-m", model,
			"--host", u.host, "--port", ports,
			"-c", "4096", "-t", "6", "-np", "1", NULL
		};
		int pid = ai_tool_spawn_detached(argv, "/tmp/llama-server.log");
		log_line(a, "Khởi động llama-server (pid %d) với %s", pid, model);
		if (pid < 0) {
			set_error(a, "Không chạy được %s.", bin);
			return -1;
		}
	}

	{
		LOCK(a);
		a->phase = AI_PHASE_LOADING;
		a->phase_start_ms = now_ms();
		snprintf(a->status, sizeof(a->status), "Đang nạp mô hình AI… (khoảng 45 giây)");
		UNLOCK(a);
	}
	for (;;) {
		if (is_aborted(a))
			return -2;
		if (check_health(a->endpoint, &loading))
			return 0;
		long long el = (now_ms() - t0) / 1000;
		if (el > 180)
			break;
		LOCK(a);
		snprintf(a->status, sizeof(a->status),
			 "Đang nạp mô hình AI… %lld giây", el);
		UNLOCK(a);
		usleep(500 * 1000);
	}
	set_error(a, "Mô hình không phản hồi sau 180 giây (%s). Xem /tmp/llama-server.log.",
		  a->endpoint);
	return -1;
}

/* ---------- streaming chat completion ---------- */

/* Returns 0 ok, -1 error, -2 aborted.  *outlen = content length. */
static int llm_stream(struct ai_agent *a, const char *body, size_t blen,
		      char *out, int cap, int *outlen)
{
	*outlen = 0;
	out[0] = 0;
	char url[220];
	snprintf(url, sizeof(url), "http://%s/v1/chat/completions", a->endpoint);
	struct ah_stream st;
	if (ah_post_stream_cb(url, body, blen, &st, 0, abort_cb, a) != 0) {
		if (is_aborted(a))
			return -2;
		set_error(a, "Không kết nối được mô hình tại %s.", a->endpoint);
		return -1;
	}
	if (st.status != 200) {
		char line[256];
		char detail[160] = "";
		/* one quick read of the error body when available */
		if (ah_stream_line(&st, line, sizeof(line)) >= 0 && line[0]) {
			snprintf(detail, sizeof(detail), ": %.120s", line);
			trim_inplace(detail);
		}
		set_error(a, "Mô hình trả về HTTP %d%s", st.status, detail);
		ah_stream_close(&st);
		return -1;
	}

	char line[4096];
	char reason[2048];
	int rlen = 0;
	reason[0] = 0;
	int got = 0;        /* bytes in out */
	int saw_done = 0;
	int stream_err = 0;
	struct aj_arena ar;
	for (;;) {
		int ln = ah_stream_line(&st, line, sizeof(line));
		if (ln < 0) {
			stream_err = st.r.err;
			break;
		}
		if (strncmp(line, "data:", 5) != 0)
			continue;
		const char *p = line + 5;
		while (*p == ' ')
			p++;
		if (!strcmp(p, "[DONE]")) {
			saw_done = 1;
			break;
		}
		aj_arena_init(&ar);
		struct aj_val *v = aj_parse(&ar, p, strlen(p), NULL, 0);
		if (v && v->type == AJ_OBJ) {
			struct aj_val *ch0 = aj_at(aj_obj_get(v, "choices"), 0);
			if (ch0) {
				struct aj_val *d = aj_obj_get(ch0, "delta");
				const char *c = aj_str(aj_obj_get(d, "content"));
				if (c && *c) {
					size_t cl = strlen(c);
					int take = (int)cl;
					if (got + take > cap - 1)
						take = cap - 1 - got;
					if (take > 0) {
						memcpy(out + got, c, (size_t)take);
						got += take;
						out[got] = 0;
					}
					LOCK(a);
					int room = AI_AGENT_TEXT_CAP - 1 - a->stream_len;
					if (room > 0) {
						int t2 = (int)cl < room ? (int)cl : room;
						memcpy(a->stream_text + a->stream_len, c,
						       (size_t)t2);
						a->stream_len += t2;
						a->stream_text[a->stream_len] = 0;
					}
					a->tokens_out++;
					if (a->phase != AI_PHASE_STREAM)
						a->phase = AI_PHASE_STREAM;
					UNLOCK(a);
				}
				const char *rc = aj_str(aj_obj_get(d, "reasoning_content"));
				if (rc && *rc) {
					size_t rl = strlen(rc);
					int room = (int)sizeof(reason) - 1 - rlen;
					if (room > 0) {
						int t2 = (int)rl < room ? (int)rl : room;
						memcpy(reason + rlen, rc, (size_t)t2);
						rlen += t2;
						reason[rlen] = 0;
					}
					LOCK(a);
					a->reasoning_len += (int)rl;
					UNLOCK(a);
				}
			}
			struct aj_val *tm = aj_obj_get(v, "timings");
			if (tm) {
				LOCK(a);
				a->prompt_tokens = (int)aj_int(aj_obj_get(tm, "prompt_n"),
							       a->prompt_tokens);
				a->gen_tokens = (int)aj_int(aj_obj_get(tm, "predicted_n"),
							    a->gen_tokens);
				a->tok_s = aj_num(aj_obj_get(tm, "predicted_per_second"),
						  a->tok_s);
				UNLOCK(a);
			}
		}
		aj_arena_free(&ar);
	}
	ah_stream_close(&st);
	if (is_aborted(a))
		return -2;
	if (!saw_done && stream_err && got == 0) {
		set_error(a, "Kết nối tới mô hình bị ngắt giữa chừng.");
		return -1;
	}
	if (got == 0 && rlen > 0) {
		/* model only produced "thinking" text: show it rather than nothing */
		int take = rlen < cap - 1 ? rlen : cap - 1;
		memcpy(out, reason, (size_t)take);
		out[take] = 0;
		trim_inplace(out);
		got = (int)strlen(out);
	}
	*outlen = got;
	return 0;
}

/* ---------- tools ---------- */

static void set_tool_result(struct ai_agent *a, int idx, int tstate,
			    const char *text, long long dt, int via_mcp)
{
	LOCK(a);
	struct ai_msg *m = &a->msgs[idx];
	free(m->text);
	size_t n = text ? strlen(text) : 0;
	if (n > TOOL_RESULT_CAP)
		n = TOOL_RESULT_CAP;
	m->text = (char *)malloc(n + 1);
	if (m->text) {
		memcpy(m->text, text ? text : "", n);
		m->text[n] = 0;
	}
	m->tstate = tstate;
	m->tool_ms = (int)dt;
	m->via_mcp = via_mcp;
	a->last_via_mcp = via_mcp;
	a->last_tool_ms = (int)dt;
	UNLOCK(a);
}

static void run_tool(struct ai_agent *a, int mcp_fd, int idx)
{
	char name[AI_AGENT_TOOL_NAME];
	char *args;
	LOCK(a);
	snprintf(name, sizeof(name), "%s", a->msgs[idx].tool);
	args = strdup(a->msgs[idx].args ? a->msgs[idx].args : "{}");
	UNLOCK(a);
	if (!args)
		args = strdup("{}");

	const struct ai_tool *t = ai_tool_find(name);
	if (!t) {
		char msg[160];
		snprintf(msg, sizeof(msg), "Không có công cụ tên \"%s\".", name);
		set_tool_result(a, idx, AI_TS_ERR, msg, 0, 0);
		log_line(a, "Công cụ ? %s: %s", name, msg);
		free(args);
		return;
	}

	if (ai_tool_needs_confirm(name)) {
		LOCK(a);
		a->pending_confirm = idx;
		a->confirm_choice = 0;
		a->phase = AI_PHASE_CONFIRM;
		a->confirm_start_ms = now_ms();
		a->msgs[idx].tstate = AI_TS_PENDING;
		snprintf(a->status, sizeof(a->status), "%s",
			 t->summary ? t->summary : name);
		pthread_cond_broadcast(&a->cv);
		if (a->confirm_cb) {
			UNLOCK(a);
			int c = a->confirm_cb(a, name, args);
			LOCK(a);
			if (c && !a->confirm_choice)
				a->confirm_choice = c ? 1 : 2;
		} else {
			while (!a->confirm_choice && !a->abort_req)
				pthread_cond_wait(&a->cv, &a->mu);
		}
		int allow = (a->confirm_choice == 1) && !a->abort_req;
		a->pending_confirm = -1;
		if (!allow) {
			a->msgs[idx].tstate = AI_TS_DENIED;
			free(a->msgs[idx].text);
			a->msgs[idx].text = strdup("Người dùng đã từ chối chạy công cụ này.");
			a->phase = AI_PHASE_TOOL;
			UNLOCK(a);
			log_line(a, "Công cụ %s bị từ chối", name);
			free(args);
			return;
		}
		UNLOCK(a);
	}

	LOCK(a);
	a->msgs[idx].tstate = AI_TS_RUNNING;
	a->phase = AI_PHASE_TOOL;
	a->phase_start_ms = now_ms();
	snprintf(a->status, sizeof(a->status), "Đang chạy công cụ %s…", name);
	UNLOCK(a);

	struct aj_buf out;
	aj_b_init(&out);
	int rc = -1, used_mcp = 0;
	long long t0 = now_ms();
	if (a->tool_mode != AI_TOOL_MODE_LOCAL && mcp_fd >= 0) {
		int is_err = 0;
		int mrc = mcp_client_call_tool(mcp_fd, name, args, &out, &is_err);
		if (mrc == 0) {
			used_mcp = 1;
			rc = is_err ? -1 : 0;
		} else if (a->tool_mode == AI_TOOL_MODE_MCP) {
			used_mcp = 1;
			rc = -1;
			aj_b_clear(&out);
			aj_b_puts(&out, "Lỗi máy chủ MCP khi gọi công cụ.");
		}
	}
	if (!used_mcp) {
		if (a->tool_mode == AI_TOOL_MODE_MCP) {
			rc = -1;
			aj_b_clear(&out);
			aj_b_puts(&out, "Không kết nối được máy chủ MCP.");
		} else {
			aj_b_clear(&out);
			rc = ai_tool_call(name, args, &out);
		}
	}
	long long dt = now_ms() - t0;
	set_tool_result(a, idx, rc == 0 ? AI_TS_OK : AI_TS_ERR,
			out.s ? out.s : "", dt, used_mcp);
	log_line(a, "Công cụ %s %s qua %s (%lld ms, %zu ký tự)", name,
		 rc == 0 ? "OK" : "LỖI", used_mcp ? "MCP" : "nội bộ", dt,
		 out.len);
	aj_b_free(&out);
	free(args);
}

/* join the results of the tools run after the latest question */
static void append_cap(char *out, size_t cap, size_t *pos, const char *s)
{
	size_t l = strlen(s);
	if (*pos + l >= cap)
		l = cap - 1 - *pos;
	if (l > 0) {
		memcpy(out + *pos, s, l);
		*pos += l;
		out[*pos] = 0;
	}
}

static void compose_tool_reply(struct ai_agent *a, int from, char *out,
			       size_t cap)
{
	out[0] = 0;
	if (cap < 2)
		return;
	size_t pos = 0;
	LOCK(a);
	for (int i = from; i < a->nmsgs; i++) {
		struct ai_msg *m = &a->msgs[i];
		if (m->role != AI_ROLE_TOOL)
			continue;
		char res[TOOL_RESULT_CAP + 1];
		char line[TOOL_RESULT_CAP + 96];
		const char *tx = m->text ? m->text : "";
		snprintf(res, sizeof(res), "%s", tx);
		trim_inplace(res);
		if (m->tstate == AI_TS_OK) {
			if (res[0]) {
				snprintf(line, sizeof(line), "%s", res);
			} else {
				snprintf(line, sizeof(line),
					 "Công cụ %s không trả về nội dung.", m->tool);
			}
		} else if (m->tstate == AI_TS_ERR) {
			if (res[0])
				snprintf(line, sizeof(line), "Lỗi: %s", res);
			else
				snprintf(line, sizeof(line),
					 "Lỗi khi chạy công cụ %s.", m->tool);
		} else if (m->tstate == AI_TS_DENIED) {
			snprintf(line, sizeof(line),
				 "Đã huỷ: bạn không cho phép chạy công cụ %s.", m->tool);
		} else {
			continue;
		}
		if (pos > 0 && out[pos - 1] != '\n')
			append_cap(out, cap, &pos, "\n");
		append_cap(out, cap, &pos, line);
	}
	UNLOCK(a);
	trim_inplace(out);
	if (!out[0])
		snprintf(out, cap, "Đã chạy công cụ nhưng không có kết quả để hiển thị.");
}

/* ---------- MCP ---------- */

static int mcp_open(struct ai_agent *a)
{
	int fd = mcp_client_connect(a->mcp_endpoint, 400);
	if (fd < 0)
		return -1;
	struct aj_buf srv;
	aj_b_init(&srv);
	if (mcp_client_initialize(fd, "nova-ai", &srv) != 0) {
		mcp_client_close(fd);
		aj_b_free(&srv);
		return -1;
	}
	LOCK(a);
	a->mcp_online = 1;
	snprintf(a->mcp_server, sizeof(a->mcp_server), "%s",
		 srv.s && srv.s[0] ? srv.s : MCP_SERVER_NAME);
	UNLOCK(a);
	aj_b_free(&srv);
	return fd;
}

/* ---------- agent router path ---------- */

/* Run locally routed tool calls and answer directly from their output.
 * Returns 0 ok, -2 aborted. */
static int run_routed(struct ai_agent *a, const struct ai_intent_call *calls,
		      int ncalls, int *mcp_fdp)
{
	int rc = 0;
	LOCK(a);
	a->phase = AI_PHASE_TOOL;
	a->phase_start_ms = now_ms();
	snprintf(a->status, sizeof(a->status), "Đang kiểm tra thiết bị…");
	a->attempts = 0;
	int tool_mode = a->tool_mode;
	UNLOCK(a);

	if (tool_mode != AI_TOOL_MODE_LOCAL) {
		*mcp_fdp = mcp_open(a);
		log_line(a, "MCP %s tại %s", *mcp_fdp >= 0 ? "kết nối" : "không khả dụng",
			 a->mcp_endpoint);
	}

	int from = -1;
	for (int i = 0; i < ncalls; i++) {
		if (is_aborted(a))
			return -2;
		log_line(a, "Định tuyến: %s → %s %s", calls[i].label, calls[i].name,
			 calls[i].args);
		int idx = commit_msg(a, AI_ROLE_TOOL, "", calls[i].name, calls[i].args);
		if (from < 0)
			from = idx;
		run_tool(a, *mcp_fdp, idx);
		if (is_aborted(a))
			return -2;
	}
	char reply[AI_AGENT_TEXT_CAP];
	compose_tool_reply(a, from, reply, sizeof(reply));
	commit_msg(a, AI_ROLE_ASSISTANT, reply, NULL, NULL);
	log_line(a, "Trả lời cục bộ (%d công cụ, %d ký tự)", ncalls,
		 (int)strlen(reply));
	rc = 0;
	return rc;
}

/* ---------- turn loop ---------- */

static int run_turn(struct ai_agent *a)
{
	int rc = -1;
	int mcp_fd = -1;

	LOCK(a);
	a->turn_start_ms = now_ms();
	a->phase = AI_PHASE_CONNECT;
	a->phase_start_ms = a->turn_start_ms;
	snprintf(a->status, sizeof(a->status), "Đang xử lý…");
	a->error[0] = 0;
	a->stream_text[0] = 0;
	a->stream_len = 0;
	a->reasoning_len = 0;
	a->tokens_out = 0;
	a->prompt_tokens = 0;
	a->gen_tokens = 0;
	a->tok_s = 0;
	a->mcp_online = 0;
	a->pending_confirm = -1;
	a->attempts = 0;
	UNLOCK(a);

	ai_agent_load_settings(a);

	char question[1200];
	question[0] = 0;
	int agent_mode;
	LOCK(a);
	agent_mode = a->agent_mode;
	if (last_user_index(a) >= 0) {
		const char *q = a->msgs[last_user_index(a)].text;
		snprintf(question, sizeof(question), "%s", q ? q : "");
	}
	UNLOCK(a);
	trim_inplace(question);

	/* 1) deterministic agent router: device/OS requests answered locally */
	if (agent_mode && question[0]) {
		struct ai_intent_call calls[3];
		int ncalls = ai_intent_route(question, calls, 3);
		if (ncalls > 0) {
			rc = run_routed(a, calls, ncalls, &mcp_fd);
			goto done;
		}
	}
	if (is_aborted(a)) {
		rc = -2;
		goto done;
	}

	/* 2) chat with the local model (with retries on degenerate replies) */
	LOCK(a);
	a->phase = AI_PHASE_CONNECT;
	a->phase_start_ms = now_ms();
	snprintf(a->status, sizeof(a->status), "Đang kiểm tra mô hình…");
	UNLOCK(a);

	int er = ensure_llm(a);
	if (er == -2) {
		rc = -2;
		goto done;
	}
	if (er != 0) {
		rc = -1;
		goto done;
	}
	LOCK(a);
	a->status[0] = 0;
	UNLOCK(a);

	if (a->tool_mode != AI_TOOL_MODE_LOCAL && !is_aborted(a)) {
		mcp_fd = mcp_open(a);
		log_line(a, "MCP %s tại %s", mcp_fd >= 0 ? "kết nối" : "không khả dụng",
			 a->mcp_endpoint);
	}

	int max_iters;
	int base_temp;
	LOCK(a);
	max_iters = a->max_iters;
	base_temp = a->temp_x100;
	UNLOCK(a);

	char vis[AI_AGENT_TEXT_CAP];
	int total_attempts = 0;
	int iters = 0;
	for (;;) {
		if (is_aborted(a)) {
			rc = -2;
			goto done;
		}
		char reply[AI_AGENT_TEXT_CAP];
		struct ap_call calls[AP_MAX_CALLS];
		int ncalls = 0;
		int good = 0;
		vis[0] = 0;

		for (int attempt = 0; attempt < CHAT_ATTEMPTS; attempt++) {
			if (is_aborted(a)) {
				rc = -2;
				goto done;
			}
			struct aj_buf body;
			aj_b_init(&body);
			int style = attempt == 1 ? 1 : attempt == 2 ? 2 : 0;
			int temp = base_temp + (attempt == 1 ? 15 :
						attempt == 2 ? 35 : 0);
			LOCK(a);
			build_body(a, &body, style, temp);
			a->phase = AI_PHASE_THINK;
			a->phase_start_ms = now_ms();
			snprintf(a->status, sizeof(a->status), "%s",
				 iters ? "Đang tổng hợp câu trả lời…" :
					 "Đang suy nghĩ…");
			a->stream_text[0] = 0;
			a->stream_len = 0;
			a->reasoning_len = 0;
			a->tokens_out = 0;
			UNLOCK(a);

			int rlen = 0;
			total_attempts++;
			int sr = llm_stream(a, body.s ? body.s : "", body.len,
					    reply, (int)sizeof(reply), &rlen);
			aj_b_free(&body);
			if (sr == -2) {
				rc = -2;
				goto done;
			}
			if (sr != 0) {
				rc = -1;
				goto done;
			}

			/* tool calls emitted by the model itself (optional) */
			ncalls = ap_parse_calls(reply, calls, AP_MAX_CALLS);
			if (ncalls > 0) {
				int keep = 0;
				for (int i = 0; i < ncalls; i++)
					if (ai_tool_find(calls[i].name))
						calls[keep++] = calls[i];
				ncalls = keep;
			}
			if (ncalls > 0 && iters < max_iters) {
				ap_strip_calls(reply, vis, sizeof(vis));
				trim_inplace(vis);
				break;
			}

			ncalls = 0;
			ap_strip_calls(reply, vis, sizeof(vis));
			trim_inplace(vis);
			if (!vis[0])
				snprintf(vis, sizeof(vis), "%s", reply);
			if (reply_is_good(question, vis)) {
				good = 1;
				break;
			}
			log_line(a, "Lần thử %d: phản hồi không dùng được (%d ký tự), thử lại",
				 attempt + 1, (int)strlen(vis));
		}

		if (ncalls > 0) {
			/* the model asked for tools: run them, then ask again */
			if (vis[0] && reply_is_good(question, vis))
				commit_msg(a, AI_ROLE_ASSISTANT, vis, NULL, NULL);
			for (int i = 0; i < ncalls; i++) {
				if (is_aborted(a)) {
					rc = -2;
					goto done;
				}
				log_line(a, "Gọi công cụ %s %s", calls[i].name,
					 calls[i].args);
				int idx = commit_msg(a, AI_ROLE_TOOL, "",
						     calls[i].name, calls[i].args);
				run_tool(a, mcp_fd, idx);
				if (is_aborted(a)) {
					rc = -2;
					goto done;
				}
			}
			commit_msg(a, AI_ROLE_HIDDEN,
				   "Dựa vào kết quả công cụ trên, hãy trả lời người dùng ngắn gọn bằng tiếng Việt.",
				   NULL, NULL);
			iters++;
			continue;
		}

		if (good) {
			commit_msg(a, AI_ROLE_ASSISTANT, vis, NULL, NULL);
			LOCK(a);
			a->attempts = total_attempts;
			int gtok = a->gen_tokens;
			UNLOCK(a);
			log_line(a, "Trả lời (%d ký tự, %d token sinh, %d lần thử)",
				 (int)strlen(vis), gtok, total_attempts);
			rc = 0;
			goto done;
		}

		/* all attempts produced degenerate text */
		char fallback[AI_AGENT_TEXT_CAP];
		LOCK(a);
		int from = first_tool_after_last_user(a);
		UNLOCK(a);
		if (iters > 0 && from >= 0) {
			compose_tool_reply(a, from, fallback, sizeof(fallback));
		} else {
			snprintf(fallback, sizeof(fallback), "%s", FALLBACK_REPLY);
		}
		commit_msg(a, AI_ROLE_ASSISTANT, fallback, NULL, NULL);
		LOCK(a);
		a->attempts = total_attempts;
		UNLOCK(a);
		log_line(a, "Mô hình không trả lời dùng được sau %d lần thử",
			 total_attempts);
		rc = 0;
		goto done;
	}

done:
	if (mcp_fd >= 0)
		mcp_client_close(mcp_fd);
	LOCK(a);
	a->busy = 0;
	a->turn_done = 1;
	a->turn_rc = rc;
	a->pending_confirm = -1;
	a->mcp_online = 0;
	if (rc == 0) {
		a->phase = AI_PHASE_DONE;
		snprintf(a->status, sizeof(a->status), "Xong sau %.1f giây",
			 (now_ms() - a->turn_start_ms) / 1000.0);
	} else if (rc == -2) {
		a->phase = AI_PHASE_ABORTED;
		snprintf(a->status, sizeof(a->status), "Đã dừng");
	} else {
		a->phase = AI_PHASE_ERROR;
		if (!a->error[0])
			snprintf(a->error, sizeof(a->error), "Có lỗi xảy ra.");
		snprintf(a->status, sizeof(a->status), "%s", a->error);
	}
	pthread_cond_broadcast(&a->cv);
	UNLOCK(a);
	return rc;
}

static void *turn_thread(void *arg)
{
	run_turn((struct ai_agent *)arg);
	return NULL;
}

static int begin_turn(struct ai_agent *a, const char *user_text)
{
	LOCK(a);
	if (a->busy) {
		UNLOCK(a);
		return -1;
	}
	a->busy = 1;
	a->turn_done = 0;
	a->turn_rc = -1;
	a->abort_req = 0;
	a->error[0] = 0;
	UNLOCK(a);
	commit_msg(a, AI_ROLE_USER, user_text ? user_text : "", NULL, NULL);
	return 0;
}

int ai_agent_start_turn(struct ai_agent *a, const char *user_text)
{
	if (begin_turn(a, user_text) != 0)
		return -1;
	pthread_t th;
	pthread_attr_t at;
	pthread_attr_init(&at);
	pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
	if (pthread_create(&th, &at, turn_thread, a) != 0) {
		pthread_attr_destroy(&at);
		LOCK(a);
		a->busy = 0;
		a->turn_done = 1;
		a->turn_rc = -1;
		a->phase = AI_PHASE_ERROR;
		snprintf(a->error, sizeof(a->error), "Không tạo được luồng xử lý.");
		UNLOCK(a);
		return -1;
	}
	pthread_attr_destroy(&at);
	return 0;
}

int ai_agent_run_sync(struct ai_agent *a, const char *user_text)
{
	if (begin_turn(a, user_text) != 0)
		return -1;
	return run_turn(a);
}

int ai_agent_is_busy(struct ai_agent *a)
{
	LOCK(a);
	int b = a->busy;
	UNLOCK(a);
	return b;
}

void ai_agent_abort(struct ai_agent *a)
{
	LOCK(a);
	a->abort_req = 1;
	if (a->phase == AI_PHASE_CONFIRM && !a->confirm_choice)
		a->confirm_choice = 2;
	pthread_cond_broadcast(&a->cv);
	UNLOCK(a);
}

void ai_agent_confirm(struct ai_agent *a, int allow)
{
	LOCK(a);
	if (a->pending_confirm >= 0 && !a->confirm_choice)
		a->confirm_choice = allow ? 1 : 2;
	pthread_cond_broadcast(&a->cv);
	UNLOCK(a);
}

void ai_agent_clear_history(struct ai_agent *a)
{
	LOCK(a);
	if (a->busy) {
		UNLOCK(a);
		return;
	}
	for (int i = 0; i < a->nmsgs; i++)
		free_msg(&a->msgs[i]);
	a->nmsgs = 0;
	a->phase = AI_PHASE_IDLE;
	a->status[0] = 0;
	a->error[0] = 0;
	a->stream_text[0] = 0;
	a->stream_len = 0;
	a->turn_done = 0;
	UNLOCK(a);
}

const char *ai_agent_phase_name(int phase)
{
	switch (phase) {
	case AI_PHASE_IDLE: return "idle";
	case AI_PHASE_CONNECT: return "connect";
	case AI_PHASE_LOADING: return "loading";
	case AI_PHASE_THINK: return "think";
	case AI_PHASE_STREAM: return "stream";
	case AI_PHASE_TOOL: return "tool";
	case AI_PHASE_CONFIRM: return "confirm";
	case AI_PHASE_DONE: return "done";
	case AI_PHASE_ERROR: return "error";
	case AI_PHASE_ABORTED: return "aborted";
	}
	return "?";
}

struct ai_agent *ai_agent_new(void)
{
	struct ai_agent *a = (struct ai_agent *)calloc(1, sizeof(*a));
	if (!a)
		return NULL;
	pthread_mutex_init(&a->mu, NULL);
	pthread_cond_init(&a->cv, NULL);
	a->self = a;
	snprintf(a->endpoint, sizeof(a->endpoint), "127.0.0.1:8080");
	snprintf(a->mcp_endpoint, sizeof(a->mcp_endpoint), "127.0.0.1:7331");
	a->tool_mode = AI_TOOL_MODE_AUTO;
	a->max_tokens = 192;
	a->max_iters = 4;
	a->auto_start = 1;
	a->agent_mode = 1;
	a->prompt_tools = 0;
	a->temp_x100 = 30;
	a->pending_confirm = -1;
	a->stream_msg = -1;
	ai_agent_load_settings(a);
	return a;
}

void ai_agent_free(struct ai_agent *a)
{
	if (!a)
		return;
	LOCK(a);
	for (int i = 0; i < a->nmsgs; i++)
		free_msg(&a->msgs[i]);
	a->nmsgs = 0;
	UNLOCK(a);
	pthread_cond_destroy(&a->cv);
	pthread_mutex_destroy(&a->mu);
	free(a);
}
