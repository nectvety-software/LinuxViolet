/* ai_intent.c - see ai_intent.h */
#include "ai_intent.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ai_json.h"

/* ---------- UTF-8 + Vietnamese normalisation ---------- */

struct nbuf {
	char s[1024];
	int pos[1024];      /* byte offset in the original for each char */
	int len;
};

static unsigned utf8_next(const char **pp)
{
	const unsigned char *p = (const unsigned char *)*pp;
	unsigned cp;
	int extra;
	if (p[0] < 0x80) {
		cp = p[0];
		extra = 0;
	} else if ((p[0] & 0xE0) == 0xC0) {
		cp = p[0] & 0x1F;
		extra = 1;
	} else if ((p[0] & 0xF0) == 0xE0) {
		cp = p[0] & 0x0F;
		extra = 2;
	} else if ((p[0] & 0xF8) == 0xF0) {
		cp = p[0] & 0x07;
		extra = 3;
	} else {
		(*pp)++;
		return 0xFFFD;
	}
	for (int i = 0; i < extra; i++) {
		if ((p[1 + i] & 0xC0) != 0x80) {
			(*pp)++;
			return 0xFFFD;
		}
		cp = (cp << 6) | (unsigned)(p[1 + i] & 0x3F);
	}
	*pp += 1 + extra;
	return cp;
}

struct vmap {
	unsigned cp;
	char a;
};

static const struct vmap VMAP[] = {
	{ 0x00E0, 'a' }, { 0x00E1, 'a' }, { 0x1EA1, 'a' }, { 0x1EA3, 'a' },
	{ 0x00E3, 'a' }, { 0x00E2, 'a' }, { 0x1EA7, 'a' }, { 0x1EA5, 'a' },
	{ 0x1EAD, 'a' }, { 0x1EA9, 'a' }, { 0x1EAB, 'a' }, { 0x0103, 'a' },
	{ 0x1EB1, 'a' }, { 0x1EAF, 'a' }, { 0x1EB7, 'a' }, { 0x1EB3, 'a' },
	{ 0x1EB5, 'a' }, { 0x00E8, 'e' }, { 0x00E9, 'e' }, { 0x1EB9, 'e' },
	{ 0x1EBB, 'e' }, { 0x1EBD, 'e' }, { 0x00EA, 'e' }, { 0x1EC1, 'e' },
	{ 0x1EBF, 'e' }, { 0x1EC7, 'e' }, { 0x1EC3, 'e' }, { 0x1EC5, 'e' },
	{ 0x00EC, 'i' }, { 0x00ED, 'i' }, { 0x1ECB, 'i' }, { 0x1EC9, 'i' },
	{ 0x0129, 'i' }, { 0x00F2, 'o' }, { 0x00F3, 'o' }, { 0x1ECD, 'o' },
	{ 0x1ECF, 'o' }, { 0x00F5, 'o' }, { 0x00F4, 'o' }, { 0x1ED3, 'o' },
	{ 0x1ED1, 'o' }, { 0x1ED9, 'o' }, { 0x1ED5, 'o' }, { 0x1ED7, 'o' },
	{ 0x01A1, 'o' }, { 0x1EDD, 'o' }, { 0x1EDB, 'o' }, { 0x1EE3, 'o' },
	{ 0x1EDF, 'o' }, { 0x1EE1, 'o' }, { 0x00F9, 'u' }, { 0x00FA, 'u' },
	{ 0x1EE5, 'u' }, { 0x1EE7, 'u' }, { 0x0169, 'u' }, { 0x01B0, 'u' },
	{ 0x1EEB, 'u' }, { 0x1EE9, 'u' }, { 0x1EF1, 'u' }, { 0x1EED, 'u' },
	{ 0x1EEF, 'u' }, { 0x00FD, 'y' }, { 0x1EF3, 'y' }, { 0x1EF5, 'y' },
	{ 0x1EF7, 'y' }, { 0x1EF9, 'y' }, { 0x0111, 'd' },
	{ 0x00C0, 'a' }, { 0x00C1, 'a' }, { 0x1EA0, 'a' }, { 0x1EA2, 'a' },
	{ 0x00C3, 'a' }, { 0x00C2, 'a' }, { 0x1EA6, 'a' }, { 0x1EA4, 'a' },
	{ 0x1EAC, 'a' }, { 0x1EA8, 'a' }, { 0x1EAA, 'a' }, { 0x0102, 'a' },
	{ 0x1EB0, 'a' }, { 0x1EAE, 'a' }, { 0x1EB6, 'a' }, { 0x1EB2, 'a' },
	{ 0x1EB4, 'a' }, { 0x00C8, 'e' }, { 0x00C9, 'e' }, { 0x1EB8, 'e' },
	{ 0x1EBA, 'e' }, { 0x1EBC, 'e' }, { 0x00CA, 'e' }, { 0x1EC0, 'e' },
	{ 0x1EBE, 'e' }, { 0x1EC6, 'e' }, { 0x1EC2, 'e' }, { 0x1EC4, 'e' },
	{ 0x00CC, 'i' }, { 0x00CD, 'i' }, { 0x1ECA, 'i' }, { 0x1EC8, 'i' },
	{ 0x0128, 'i' }, { 0x00D2, 'o' }, { 0x00D3, 'o' }, { 0x1ECC, 'o' },
	{ 0x1ECE, 'o' }, { 0x00D5, 'o' }, { 0x00D4, 'o' }, { 0x1ED2, 'o' },
	{ 0x1ED0, 'o' }, { 0x1ED8, 'o' }, { 0x1ED4, 'o' }, { 0x1ED6, 'o' },
	{ 0x01A0, 'o' }, { 0x1EDC, 'o' }, { 0x1EDA, 'o' }, { 0x1EE2, 'o' },
	{ 0x1EDE, 'o' }, { 0x1EE0, 'o' }, { 0x00D9, 'u' }, { 0x00DA, 'u' },
	{ 0x1EE4, 'u' }, { 0x1EE6, 'u' }, { 0x0168, 'u' }, { 0x01AF, 'u' },
	{ 0x1EEA, 'u' }, { 0x1EE8, 'u' }, { 0x1EF0, 'u' }, { 0x1EEC, 'u' },
	{ 0x1EEE, 'u' }, { 0x00DD, 'y' }, { 0x1EF2, 'y' }, { 0x1EF4, 'y' },
	{ 0x1EF6, 'y' }, { 0x1EF8, 'y' }, { 0x0110, 'd' },
};

static char vn_map(unsigned cp)
{
	if (cp >= 0x0300 && cp <= 0x0323)
		return 0;       /* combining marks */
	for (size_t i = 0; i < sizeof(VMAP) / sizeof(VMAP[0]); i++)
		if (VMAP[i].cp == cp)
			return VMAP[i].a;
	return 0;
}

static int wordc(char c);

static void normalize(const char *in, struct nbuf *n)
{
	n->len = 0;
	const char *p = in;
	while (*p && n->len < 1023) {
		const char *start = p;
		unsigned cp = utf8_next(&p);
		char c = 0;
		if (cp < 128) {
			char lc = (char)tolower((int)cp);
			c = wordc(lc) ? lc : ' ';
		} else {
			c = vn_map(cp);
		}
		if (!c)
			continue;
		if (c == ' ' && (n->len == 0 || n->s[n->len - 1] == ' '))
			continue;       /* collapse punctuation/space runs */
		n->s[n->len] = c;
		n->pos[n->len] = (int)(start - in);
		n->len++;
	}
	n->s[n->len] = 0;
	n->pos[n->len] = (int)(p - in);
}

/* ---------- matching helpers ---------- */

static int wordc(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

static int find_phrase(const char *h, const char *p)
{
	size_t pl = strlen(p);
	if (!pl)
		return -1;
	const char *s = h;
	while ((s = strstr(s, p))) {
		int before = (s == h) || !wordc(s[-1]);
		int after = !wordc(s[pl]);
		if (before && after)
			return (int)(s - h);
		s++;
	}
	return -1;
}

static int has_any(const char *h, const char *const *kws)
{
	for (int i = 0; kws[i]; i++)
		if (find_phrase(h, kws[i]) >= 0)
			return 1;
	return 0;
}

static const char *const KW_BATTERY[] = { "pin", "battery", "con pin", "dung luong pin",
					  "nhiet do pin", "sac pin", NULL };
static const char *const KW_WIFI[] = { "wifi", "wi fi", "mang khong day", "ssid",
				       "ket noi mang", "mang may tinh", NULL };
static const char *const KW_BT[] = { "bluetooth", NULL };
static const char *const KW_USB[] = { "usb", NULL };
static const char *const KW_IOT[] = { "iot", "thiet bi iot", "esp32", NULL };
static const char *const KW_DATETIME[] = { "may gio", "gio hien tai", "bay gio",
					   "ngay may", "hom nay", "thu may",
					   "ngay gio", "thoi gian hien tai",
					   "what time", "date", NULL };
static const char *const KW_APPS[] = { "ung dung", "app", "phan mem", "da cai", NULL };
static const char *const KW_DEVICE[] = { "cau hinh", "thong tin thiet bi",
					 "thong tin may", "bo nho", "ram", "cpu",
					 "he dieu hanh", "phien ban", "uptime",
					 "hoat dong bao lau", "chay bao lau",
					 "dung luong o", "con trong", "thong so",
					 "thong tin he thong", NULL };
static const char *const KW_EXEC[] = { "chay lenh", "thuc thi lenh", "thuc thi",
				       "chay shell", "lenh shell", "exec",
				       "terminal", "ma lenh", NULL };
static const char *const KW_WRITE[] = { "ghi vao", "ghi tep", "ghi file", "tao tep",
					"tao file", "luu vao", "write file",
					"write to", NULL };
static const char *const KW_READ[] = { "doc tep", "doc file", "xem tep", "xem file",
				       "xem noi dung", "noi dung tep",
				       "noi dung cua", "noi dung file",
				       "read file", "doc ", NULL };
static const char *const KW_LIST[] = { "liet ke", "danh sach", "thu muc", "folder",
				       "directory", "cay thu muc", "co gi trong", NULL };
static const char *const KW_SETTINGS[] = { "do sang", "brightness", "chu de",
					   "theme", "giao dien", "rotation",
					   "xoay man hinh", "xoay hinh", "co chu",
					   "font scale", "cai dat", "setting",
					   "cau hinh he thong", NULL };

/* ---------- value extraction ---------- */

static int path_char(char c)
{
	return c && c != ' ' && c != '\t' && c != '\n' && c != ',' && c != ';' &&
	       c != '\'' && c != '"' && c != '!' && c != '?' && c != ')';
}

/* First absolute path in the original text (byte offsets preserved). */
static int extract_path(const char *orig, char *out, int cap)
{
	for (const char *p = orig; *p; p++) {
		if (*p != '/')
			continue;
		if (p != orig && !strchr(" \t\n:(\"'", p[-1]))
			continue;
		if (p[1] == '/' || !p[1])
			continue;
		int n = 0;
		out[n++] = '/';
		p++;
		while (*p && path_char(*p) && n < cap - 1)
			out[n++] = *p++;
		while (n > 1 && (out[n - 1] == '.' || out[n - 1] == ':'))
			n--;
		out[n] = 0;
		if (n > 0)
			return n;
	}
	return -1;
}

/* First integer in h[from..]. Returns 1 when found. */
static int int_after(const struct nbuf *n, int from, int *out)
{
	int i = from;
	while (i < n->len && !isdigit((unsigned char)n->s[i]) &&
	       i - from < 16)   /* only "la 50", ": 50", "thanh 50" ... */
		i++;
	if (i >= n->len || !isdigit((unsigned char)n->s[i]))
		return 0;
	int v = 0;
	while (i < n->len && isdigit((unsigned char)n->s[i])) {
		v = v * 10 + (n->s[i] - '0');
		if (v > 100000)
			break;
		i++;
	}
	*out = v;
	return 1;
}

static void copy_trim(const char *s, int len, char *out, int cap)
{
	while (len > 0 && (s[0] == ' ' || s[0] == '\t' || s[0] == '\n' || s[0] == ':')) {
		s++;
		len--;
	}
	while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
			   s[len - 1] == '\n' || s[len - 1] == '.' ||
			   s[len - 1] == '\'' || s[len - 1] == '"'))
		len--;
	if (len < 0)
		len = 0;
	if (len > cap - 1)
		len = cap - 1;
	memcpy(out, s, (size_t)len);
	out[len] = 0;
}

static void mk(struct ai_intent_call *c, const char *name, const char *label,
	       struct aj_buf *args)
{
	snprintf(c->name, sizeof(c->name), "%s", name);
	snprintf(c->label, sizeof(c->label), "%s", label);
	snprintf(c->args, sizeof(c->args), "%s", args && args->s ? args->s : "{}");
}

/* ---------- router ---------- */

int ai_intent_route(const char *question, struct ai_intent_call *out, int max)
{
	if (!question || !*question || max <= 0)
		return 0;
	struct nbuf n;
	normalize(question, &n);
	const char *h = n.s;
	int count = 0;
	char path[256];
	int has_path = extract_path(question, path, sizeof(path)) > 0;

	/* 1) exec: shell command */
	if (count < max && !has_any(h, KW_READ) && !has_any(h, KW_WRITE)) {
		for (int i = 0; KW_EXEC[i] && count < max; i++) {
			int k = find_phrase(h, KW_EXEC[i]);
			if (k < 0)
				continue;
			int end = k + (int)strlen(KW_EXEC[i]);
			int off = end < n.len ? n.pos[end] : (int)strlen(question);
			char cmd[512];
			const char *src = question + off;
			/* skip leading spaces / ':' / quotes / "command" */
			while (*src == ' ' || *src == '\t' || *src == ':' ||
			       *src == '"' || *src == '\'')
				src++;
			if (!strncmp(src, "command", 7) &&
			    (src[7] == ' ' || src[7] == ':'))
				src += 7;
			else if (!strncmp(src, "cmd", 3) &&
				 (src[3] == ' ' || src[3] == ':'))
				src += 3;
			while (*src == ' ' || *src == '\t' || *src == ':')
				src++;
			copy_trim(src, (int)strlen(src), cmd, sizeof(cmd));
			if (cmd[0]) {
				struct aj_buf b;
				aj_b_init(&b);
				aj_b_puts(&b, "{\"command\":");
				aj_b_jstr(&b, cmd);
				aj_b_putc(&b, '}');
				mk(&out[count++], "exec", "Chạy lệnh shell", &b);
				aj_b_free(&b);
			}
			break;
		}
	}

	/* 2) write_file: "ghi vào /path: nội dung" */
	if (count < max && has_path && has_any(h, KW_WRITE)) {
		const char *pp = strstr(question, path);
		if (pp) {
			const char *after = pp + strlen(path);
			while (*after == ' ' || *after == '\t')
				after++;
			if (*after == ':')
				after++;
			else if (*after == '"' || *after == '\'')
				after++;
			char content[480];
			copy_trim(after, (int)strlen(after), content, sizeof(content));
			if (content[0]) {
				struct aj_buf b;
				aj_b_init(&b);
				aj_b_puts(&b, "{\"path\":");
				aj_b_jstr(&b, path);
				aj_b_puts(&b, ",\"content\":");
				aj_b_jstr(&b, content);
				aj_b_putc(&b, '}');
				mk(&out[count++], "write_file", "Ghi tệp", &b);
				aj_b_free(&b);
			}
		}
	}

	/* 3) read_file */
	if (count < max && has_path && has_any(h, KW_READ)) {
		struct aj_buf b;
		aj_b_init(&b);
		aj_b_puts(&b, "{\"path\":");
		aj_b_jstr(&b, path);
		aj_b_puts(&b, ",\"max_bytes\":3000}");
		mk(&out[count++], "read_file", "Đọc tệp", &b);
		aj_b_free(&b);
	}

	/* 4) list_dir (skipped when the request is about apps) */
	if (count < max && count == 0 && has_any(h, KW_LIST) &&
	    !has_any(h, KW_APPS) && !has_any(h, KW_IOT) &&
	    find_phrase(h, "thiet bi") < 0) {
		char dir[256];
		if (has_path) {
			snprintf(dir, sizeof(dir), "%s", path);
		} else if (find_phrase(h, "goc") >= 0 || find_phrase(h, "root") >= 0) {
			snprintf(dir, sizeof(dir), "/");
		} else {
			snprintf(dir, sizeof(dir), "/opt/state");
		}
		struct aj_buf b;
		aj_b_init(&b);
		aj_b_puts(&b, "{\"path\":");
		aj_b_jstr(&b, dir);
		aj_b_putc(&b, '}');
		mk(&out[count++], "list_dir", "Xem thư mục", &b);
		aj_b_free(&b);
	}

	/* 5) settings (not when the request is really about a file / command) */
	int file_tool = count > 0 && (!strcmp(out[0].name, "read_file") ||
				      !strcmp(out[0].name, "write_file") ||
				      !strcmp(out[0].name, "exec") ||
				      !strcmp(out[0].name, "list_dir"));
	if (count < max && !file_tool && has_any(h, KW_SETTINGS)) {
		int handled = 0;
		int k;
		/* brightness */
		k = find_phrase(h, "do sang");
		if (k < 0)
			k = find_phrase(h, "brightness");
		if (k >= 0 && count < max) {
			int v;
			struct aj_buf b;
			aj_b_init(&b);
			if (int_after(&n, k + 2, &v)) {
				char vs[16];
				snprintf(vs, sizeof(vs), "%d", v < 0 ? 0 : v > 100 ? 100 : v);
				aj_b_puts(&b, "{\"action\":\"set\",\"key\":\"brightness\",\"value\":");
				aj_b_jstr(&b, vs);
				aj_b_putc(&b, '}');
				mk(&out[count++], "settings", "Đặt độ sáng", &b);
			} else {
				aj_b_puts(&b, "{\"action\":\"get\",\"key\":\"brightness\"}");
				mk(&out[count++], "settings", "Độ sáng màn hình", &b);
			}
			aj_b_free(&b);
			handled = 1;
		}
		/* theme */
		k = find_phrase(h, "chu de");
		if (k < 0)
			k = find_phrase(h, "theme");
		if (k >= 0 && count < max) {
			struct aj_buf b;
			aj_b_init(&b);
			const char *val = NULL;
			if (find_phrase(h, "dark") >= 0 || find_phrase(h, "ban dem") >= 0 ||
			    find_phrase(h, "toi") >= 0)
				val = "dark";
			else if (find_phrase(h, "light") >= 0 ||
				 (find_phrase(h, "sang") >= 0 && find_phrase(h, "do sang") < 0))
				val = "light";
			if (val) {
				aj_b_puts(&b, "{\"action\":\"set\",\"key\":\"theme\",\"value\":");
				aj_b_jstr(&b, val);
				aj_b_putc(&b, '}');
				mk(&out[count++], "settings", "Đặt chủ đề", &b);
			} else {
				aj_b_puts(&b, "{\"action\":\"get\",\"key\":\"theme\"}");
				mk(&out[count++], "settings", "Chủ đề", &b);
			}
			aj_b_free(&b);
			handled = 1;
		}
		/* rotation */
		k = find_phrase(h, "xoay man hinh");
		if (k < 0)
			k = find_phrase(h, "xoay hinh");
		if (k < 0)
			k = find_phrase(h, "rotation");
		if (k < 0)
			k = find_phrase(h, "xoay");
		if (k >= 0 && count < max) {
			int v;
			struct aj_buf b;
			aj_b_init(&b);
			if (int_after(&n, k + 2, &v)) {
				char vs[16];
				snprintf(vs, sizeof(vs), "%d", v);
				aj_b_puts(&b, "{\"action\":\"set\",\"key\":\"rotation\",\"value\":");
				aj_b_jstr(&b, vs);
				aj_b_putc(&b, '}');
				mk(&out[count++], "settings", "Xoay màn hình", &b);
			} else {
				aj_b_puts(&b, "{\"action\":\"get\",\"key\":\"rotation\"}");
				mk(&out[count++], "settings", "Góc xoay màn hình", &b);
			}
			aj_b_free(&b);
			handled = 1;
		}
		/* font scale */
		k = find_phrase(h, "co chu");
		if (k < 0)
			k = find_phrase(h, "font scale");
		if (k < 0)
			k = find_phrase(h, "font");
		if (k >= 0 && count < max) {
			int v;
			struct aj_buf b;
			aj_b_init(&b);
			if (int_after(&n, k + 2, &v)) {
				char vs[16];
				snprintf(vs, sizeof(vs), "%d", v < 70 ? 70 : v > 200 ? 200 : v);
				aj_b_puts(&b, "{\"action\":\"set\",\"key\":\"font_scale\",\"value\":");
				aj_b_jstr(&b, vs);
				aj_b_putc(&b, '}');
				mk(&out[count++], "settings", "Đặt cỡ chữ", &b);
			} else {
				aj_b_puts(&b, "{\"action\":\"get\",\"key\":\"font_scale\"}");
				mk(&out[count++], "settings", "Cỡ chữ", &b);
			}
			aj_b_free(&b);
			handled = 1;
		}
		/* generic "cài đặt" -> read the three common keys */
		if (!handled && (find_phrase(h, "cai dat") >= 0 ||
				 find_phrase(h, "setting") >= 0 ||
				 find_phrase(h, "cau hinh he thong") >= 0)) {
			const char *keys[] = { "brightness", "theme", "font_scale" };
			const char *labels[] = { "Độ sáng màn hình", "Chủ đề", "Cỡ chữ" };
			for (int i = 0; i < 3 && count < max; i++) {
				struct aj_buf b;
				aj_b_init(&b);
				aj_b_printf(&b, "{\"action\":\"get\",\"key\":\"%s\"}", keys[i]);
				mk(&out[count++], "settings", labels[i], &b);
				aj_b_free(&b);
			}
		}
	}

	/* 6) simple one-shot tools */
	struct {
		const char *const *kws;
		const char *name;
		const char *label;
	} simple[] = {
		{ KW_BATTERY, "battery", "Kiểm tra pin" },
		{ KW_WIFI, "wifi_status", "Trạng thái Wi-Fi" },
		{ KW_BT, "bluetooth_status", "Trạng thái Bluetooth" },
		{ KW_USB, "usb_devices", "Thiết bị USB" },
		{ KW_IOT, "iot_devices", "Thiết bị IoT" },
		{ KW_DATETIME, "datetime", "Ngày giờ hiện tại" },
		{ KW_APPS, "apps", "Ứng dụng đã cài" },
		{ KW_DEVICE, "device_info", "Thông tin thiết bị" },
	};
	for (size_t i = 0; i < sizeof(simple) / sizeof(simple[0]); i++) {
		if (count >= max)
			break;
		if (!has_any(h, simple[i].kws))
			continue;
		struct aj_buf b;
		aj_b_init(&b);
		aj_b_puts(&b, "{}");
		mk(&out[count++], simple[i].name, simple[i].label, &b);
		aj_b_free(&b);
	}

	return count;
}

/* Fold text to lowercase ASCII words separated by single spaces (Vietnamese
 * diacritics removed).  Used by the agent to compare a model reply with the
 * question (echo detection) and to spot degenerate repetitions. */
void ai_text_fold(const char *in, char *out, size_t cap)
{
	if (!out || cap == 0)
		return;
	out[0] = 0;
	if (!in)
		return;
	size_t o = 0;
	int last_space = 1;
	const char *p = in;
	while (*p && o + 1 < cap) {
		unsigned cp = utf8_next(&p);
		char c = 0;
		if (cp < 128) {
			if (isalnum((int)cp))
				c = (char)tolower((int)cp);
		} else {
			c = vn_map(cp);
		}
		if (c && c != ' ') {
			out[o++] = c;
			last_space = 0;
		} else if (!last_space) {
			out[o++] = ' ';
			last_space = 1;
		}
	}
	while (o > 0 && out[o - 1] == ' ')
		o--;
	out[o] = 0;
}
