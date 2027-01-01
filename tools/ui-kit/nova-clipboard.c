/* Shared OS clipboard implementation (see nova-clipboard.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "nova-clipboard.h"

#define CLIP_MAX_LOAD 128

struct clip_ent {
	long long seq;
	int kind;
	char label[NV_CLIP_LABEL_CAP];
};

static const char *clip_base(void)
{
	const char *b = getenv("NOVA_STATE_DIR");
	return (b && *b) ? b : "/opt/state";
}

static void clip_dir(char *out, size_t n)
{
	snprintf(out, n, "%s/clipboard.d", clip_base());
}

static void clip_index_path(char *out, size_t n)
{
	snprintf(out, n, "%s/clipboard.d/index", clip_base());
}

static void clip_legacy_path(char *out, size_t n)
{
	snprintf(out, n, "%s/clipboard", clip_base());
}

static void clip_payload_path(char *out, size_t n, long long seq, const char *ext)
{
	snprintf(out, n, "%s/clipboard.d/%lld.%s", clip_base(), seq, ext);
}

static const char *clip_ext(int kind)
{
	return kind == NV_CLIP_FILE || kind == NV_CLIP_IMAGE ? "paths" : "txt";
}

static int clip_ensure_dir(void)
{
	char base[1024], d[1024];
	char *p;
	snprintf(base, sizeof(base), "%s", clip_base());
	for (p = base + 1; *p; p++) {
		if (*p != '/')
			continue;
		*p = 0;
		if (mkdir(base, 0755) != 0 && errno != EEXIST)
			return -1;
		*p = '/';
	}
	if (mkdir(base, 0755) != 0 && errno != EEXIST)
		return -1;
	clip_dir(d, sizeof(d));
	if (mkdir(d, 0755) != 0 && errno != EEXIST)
		return -1;
	return 0;
}

static void clip_label_sanitize(char *s)
{
	for (; *s; s++)
		if (*s == '\t' || *s == '\r' || *s == '\n')
			*s = ' ';
}

static void clip_basename(const char *path, char *out, size_t n)
{
	size_t len = strlen(path);
	while (len > 1 && path[len - 1] == '/')
		len--;
	const char *start = path;
	for (size_t i = 0; i < len; i++)
		if (path[i] == '/')
			start = path + i + 1;
	size_t bl = len - (size_t)(start - path);
	if (bl >= n)
		bl = n - 1;
	memcpy(out, start, bl);
	out[bl] = 0;
	if (!out[0])
		snprintf(out, n, "%s", path);
}

/* Load the index sorted newest-first (highest seq first). Returns count. */
static int clip_load(struct clip_ent *ents, int max)
{
	char p[1024];
	clip_index_path(p, sizeof(p));
	FILE *f = fopen(p, "r");
	if (!f)
		return 0;
	int n = 0;
	char line[1024];
	while (fgets(line, sizeof(line), f) && n < max) {
		long long seq;
		int kind;
		char lab[NV_CLIP_LABEL_CAP];
		lab[0] = 0;
		/* Label is the remainder of the line (spaces allowed). */
		char *t1 = strchr(line, '\t');
		if (!t1)
			continue;
		seq = strtoll(line, NULL, 10);
		char *t2 = strchr(t1 + 1, '\t');
		if (!t2)
			continue;
		kind = (int)strtol(t1 + 1, NULL, 10);
		const char *lb = t2 + 1;
		size_t ll = strlen(lb);
		while (ll && (lb[ll - 1] == '\n' || lb[ll - 1] == '\r'))
			ll--;
		if (ll >= sizeof(lab))
			ll = sizeof(lab) - 1;
		memcpy(lab, lb, ll);
		lab[ll] = 0;
		if (seq <= 0 || kind < NV_CLIP_TEXT || kind > NV_CLIP_URI)
			continue;
		ents[n].seq = seq;
		ents[n].kind = kind;
		snprintf(ents[n].label, sizeof(ents[n].label), "%s", lab);
		n++;
	}
	fclose(f);
	/* Insertion sort, newest first (histories are tiny). */
	for (int i = 1; i < n; i++) {
		struct clip_ent tmp = ents[i];
		int j = i - 1;
		while (j >= 0 && ents[j].seq < tmp.seq) {
			ents[j + 1] = ents[j];
			j--;
		}
		ents[j + 1] = tmp;
	}
	return n;
}

static int clip_write_index(struct clip_ent *ents, int n)
{
	char p[1024], tmp[1080];
	clip_index_path(p, sizeof(p));
	snprintf(tmp, sizeof(tmp), "%s.tmp", p);
	FILE *f = fopen(tmp, "w");
	if (!f)
		return -1;
	/* Index is stored oldest-first; reads sort anyway. */
	for (int i = n - 1; i >= 0; i--)
		fprintf(f, "%lld\t%d\t%s\n", ents[i].seq, ents[i].kind, ents[i].label);
	fclose(f);
	return rename(tmp, p) == 0 ? 0 : -1;
}

static void clip_delete_entry_files(long long seq, int kind)
{
	char p[1024];
	clip_payload_path(p, sizeof(p), seq, clip_ext(kind));
	unlink(p);
}

static int clip_remove_seq(long long seq)
{
	struct clip_ent ents[CLIP_MAX_LOAD];
	int n = clip_load(ents, CLIP_MAX_LOAD);
	int out = n, found = 0;
	for (int i = 0; i < n; i++) {
		if (ents[i].seq == seq) {
			clip_delete_entry_files(seq, ents[i].kind);
			memmove(&ents[i], &ents[i + 1],
				(size_t)(n - i - 1) * sizeof(ents[0]));
			n--;
			found = 1;
			break;
		}
	}
	(void)out;
	if (found)
		return clip_write_index(ents, n);
	return -1;
}

/* Keep the legacy single-file clipboard pointing at the newest entry so
 * pre-history readers (old browser builds) still see the latest copy. */
static void clip_sync_legacy(void)
{
	struct clip_ent ents[CLIP_MAX_LOAD];
	int n = clip_load(ents, CLIP_MAX_LOAD);
	char lp[1024];
	clip_legacy_path(lp, sizeof(lp));
	FILE *f = fopen(lp, "w");
	if (!f)
		return;
	if (n > 0) {
		char p[1024];
		clip_payload_path(p, sizeof(p), ents[0].seq, clip_ext(ents[0].kind));
		FILE *in = fopen(p, "rb");
		if (in) {
			char buf[8192];
			size_t want = ents[0].kind == NV_CLIP_TEXT ? 65536 : sizeof(buf);
			size_t total = 0, r;
			while (total < want && (r = fread(buf, 1, sizeof(buf), in)) > 0) {
				if (total + r > want)
					r = want - total;
				fwrite(buf, 1, r, f);
				total += r;
			}
			fclose(in);
		}
	}
	fclose(f);
}

static int clip_migrated;
static int clip_add_common(int kind, const char *label,
			   const char *payload, size_t payload_len);

/* One-time migration of the pre-history legacy file into a TEXT entry. */
static void clip_ensure_migrated(void)
{
	if (clip_migrated)
		return;
	clip_migrated = 1;
	struct clip_ent ents[CLIP_MAX_LOAD];
	if (clip_load(ents, CLIP_MAX_LOAD) > 0)
		return;
	char lp[1024];
	clip_legacy_path(lp, sizeof(lp));
	FILE *f = fopen(lp, "rb");
	if (!f)
		return;
	char *buf = malloc(65537);
	if (!buf) {
		fclose(f);
		return;
	}
	size_t n = fread(buf, 1, 65536, f);
	fclose(f);
	while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
		n--;
	buf[n] = 0;
	if (n) {
		char lab[NV_CLIP_LABEL_CAP];
		size_t ll = 0;
		while (buf[ll] && buf[ll] != '\n' && ll < sizeof(lab) - 1) {
			lab[ll] = buf[ll];
			ll++;
		}
		lab[ll] = 0;
		clip_label_sanitize(lab);
		clip_add_common(NV_CLIP_TEXT, lab, buf, n);
	}
	free(buf);
}

/* Read a whole payload file (capped). Caller frees. NULL on error. */
static char *clip_read_payload(long long seq, int kind, size_t *len_out,
			       size_t cap)
{
	char p[1024];
	clip_payload_path(p, sizeof(p), seq, clip_ext(kind));
	FILE *f = fopen(p, "rb");
	if (!f)
		return NULL;
	char *buf = malloc(cap + 1);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	size_t n = fread(buf, 1, cap, f);
	fclose(f);
	buf[n] = 0;
	if (len_out)
		*len_out = n;
	return buf;
}

static int clip_add_common(int kind, const char *label,
			   const char *payload, size_t payload_len)
{
	clip_ensure_migrated();
	if (clip_ensure_dir() != 0)
		return -1;

	struct clip_ent ents[CLIP_MAX_LOAD];
	int n = clip_load(ents, CLIP_MAX_LOAD);

	/* De-duplicate: identical payload -> drop the old entry; the new
	 * one takes the front of the history. */
	for (int i = 0; i < n; i++) {
		if (ents[i].kind != kind)
			continue;
		size_t olen = 0;
		char *old = clip_read_payload(ents[i].seq, kind, &olen,
					      payload_len > NV_CLIP_TEXT_MAX
						  ? NV_CLIP_TEXT_MAX
						  : payload_len);
		/* Only an exact whole-file match counts as a duplicate. */
		char p[1024];
		clip_payload_path(p, sizeof(p), ents[i].seq, clip_ext(kind));
		struct stat st;
		int exact = old && stat(p, &st) == 0 &&
			    (size_t)st.st_size == payload_len &&
			    olen == payload_len &&
			    memcmp(old, payload, payload_len) == 0;
		free(old);
		if (exact) {
			clip_remove_seq(ents[i].seq);
			n = clip_load(ents, CLIP_MAX_LOAD);
			break;
		}
	}

	long long seq = 1;
	for (int i = 0; i < n; i++)
		if (ents[i].seq >= seq)
			seq = ents[i].seq + 1;

	char p[1024], tmp[1080];
	clip_payload_path(p, sizeof(p), seq, clip_ext(kind));
	snprintf(tmp, sizeof(tmp), "%s.tmp", p);
	FILE *f = fopen(tmp, "wb");
	if (!f)
		return -1;
	if (payload_len && fwrite(payload, 1, payload_len, f) != payload_len) {
		fclose(f);
		unlink(tmp);
		return -1;
	}
	fclose(f);
	if (rename(tmp, p) != 0) {
		unlink(tmp);
		return -1;
	}

	char ipath[1024];
	clip_index_path(ipath, sizeof(ipath));
	f = fopen(ipath, "a");
	if (!f)
		return -1;
	fprintf(f, "%lld\t%d\t%s\n", seq, kind, label);
	fclose(f);

	/* Prune oldest entries beyond the cap. */
	n = clip_load(ents, CLIP_MAX_LOAD);
	while (n > NV_CLIP_MAX) {
		clip_remove_seq(ents[n - 1].seq);
		n = clip_load(ents, CLIP_MAX_LOAD);
	}

	clip_sync_legacy();
	return 0;
}

int nv_clip_count(void)
{
	clip_ensure_migrated();
	struct clip_ent ents[CLIP_MAX_LOAD];
	return clip_load(ents, CLIP_MAX_LOAD);
}

static int clip_entry_at(int idx, struct clip_ent *out)
{
	clip_ensure_migrated();
	struct clip_ent ents[CLIP_MAX_LOAD];
	int n = clip_load(ents, CLIP_MAX_LOAD);
	if (idx < 0 || idx >= n)
		return -1;
	*out = ents[idx];
	return 0;
}

int nv_clip_kind(int idx)
{
	struct clip_ent e;
	return clip_entry_at(idx, &e) == 0 ? e.kind : -1;
}

int nv_clip_label(int idx, char *out, size_t cap)
{
	struct clip_ent e;
	if (!out || cap == 0)
		return -1;
	out[0] = 0;
	if (clip_entry_at(idx, &e) != 0)
		return -1;
	snprintf(out, cap, "%s", e.label);
	return 0;
}

int nv_clip_text(int idx, char *out, size_t cap)
{
	struct clip_ent e;
	if (clip_entry_at(idx, &e) != 0)
		return -1;
	if (e.kind != NV_CLIP_TEXT && e.kind != NV_CLIP_URI)
		return -1;
	size_t len = 0;
	char *buf = clip_read_payload(e.seq, e.kind, &len, NV_CLIP_TEXT_MAX);
	if (!buf)
		return -1;
	if (out && cap) {
		size_t cpl = len < cap - 1 ? len : cap - 1;
		memcpy(out, buf, cpl);
		out[cpl] = 0;
	}
	free(buf);
	return (int)len;
}

int nv_clip_path_count(int idx)
{
	struct clip_ent e;
	if (clip_entry_at(idx, &e) != 0)
		return -1;
	if (e.kind != NV_CLIP_FILE && e.kind != NV_CLIP_IMAGE)
		return -1;
	char p[1024];
	clip_payload_path(p, sizeof(p), e.seq, "paths");
	FILE *f = fopen(p, "r");
	if (!f)
		return -1;
	int n = 0;
	char line[1024];
	while (fgets(line, sizeof(line), f))
		if (line[0] && line[0] != '\n')
			n++;
	fclose(f);
	return n;
}

int nv_clip_paths(int idx, char *out, size_t cap)
{
	struct clip_ent e;
	if (!out || cap == 0)
		return -1;
	out[0] = 0;
	if (clip_entry_at(idx, &e) != 0)
		return -1;
	if (e.kind != NV_CLIP_FILE && e.kind != NV_CLIP_IMAGE)
		return -1;
	char p[1024];
	clip_payload_path(p, sizeof(p), e.seq, "paths");
	FILE *f = fopen(p, "rb");
	if (!f)
		return -1;
	size_t n = fread(out, 1, cap - 1, f);
	fclose(f);
	out[n] = 0;
	return 0;
}

int nv_clip_latest_text(char *out, size_t cap)
{
	clip_ensure_migrated();
	struct clip_ent ents[CLIP_MAX_LOAD];
	int n = clip_load(ents, CLIP_MAX_LOAD);
	for (int i = 0; i < n; i++) {
		if (ents[i].kind != NV_CLIP_TEXT)
			continue;
		size_t len = 0;
		char *buf = clip_read_payload(ents[i].seq, NV_CLIP_TEXT, &len,
					      NV_CLIP_TEXT_MAX);
		if (!buf)
			continue;
		if (out && cap) {
			size_t cpl = len < cap - 1 ? len : cap - 1;
			memcpy(out, buf, cpl);
			out[cpl] = 0;
		}
		free(buf);
		return 1;
	}
	if (out && cap)
		out[0] = 0;
	return 0;
}

int nv_clip_latest_file_idx(void)
{
	clip_ensure_migrated();
	struct clip_ent ents[CLIP_MAX_LOAD];
	int n = clip_load(ents, CLIP_MAX_LOAD);
	for (int i = 0; i < n; i++)
		if (ents[i].kind == NV_CLIP_FILE || ents[i].kind == NV_CLIP_IMAGE)
			return i;
	return -1;
}

static void clip_text_label(const char *text, char *out, size_t n)
{
	size_t ll = 0;
	while (text[ll] && text[ll] != '\n' && text[ll] != '\r' &&
	       ll < n - 1) {
		out[ll] = text[ll];
		ll++;
	}
	out[ll] = 0;
	clip_label_sanitize(out);
	if (!out[0])
		snprintf(out, n, "(trống)");
}

int nv_clip_add_text(const char *text)
{
	if (!text || !text[0])
		return -1;
	size_t len = strlen(text);
	if (len > NV_CLIP_TEXT_MAX)
		len = NV_CLIP_TEXT_MAX;
	char lab[NV_CLIP_LABEL_CAP];
	clip_text_label(text, lab, sizeof(lab));
	return clip_add_common(NV_CLIP_TEXT, lab, text, len);
}

int nv_clip_is_image_path(const char *path)
{
	if (!path)
		return 0;
	static const char *exts[] = { ".jpg", ".jpeg", ".png", ".gif",
				      ".webp", ".bmp", ".svg", NULL };
	size_t len = strlen(path);
	for (int i = 0; exts[i]; i++) {
		size_t el = strlen(exts[i]);
		if (len > el && strcasecmp(path + len - el, exts[i]) == 0)
			return 1;
	}
	return 0;
}

int nv_clip_add_file(const char *path)
{
	if (!path || !path[0])
		return -1;
	struct stat st;
	if (stat(path, &st) != 0)
		return -1;
	char lab[NV_CLIP_LABEL_CAP];
	clip_basename(path, lab, sizeof(lab));
	if (nv_clip_is_image_path(path) && !S_ISDIR(st.st_mode))
		return clip_add_common(NV_CLIP_IMAGE, lab, path, strlen(path));
	/* Single non-image path: store as a one-line FILE payload. */
	char *buf = malloc(strlen(path) + 2);
	if (!buf)
		return -1;
	size_t bl = (size_t)snprintf(buf, strlen(path) + 2, "%s\n", path);
	int rc = clip_add_common(NV_CLIP_FILE, lab, buf, bl);
	free(buf);
	return rc;
}

int nv_clip_add_files(const char *const *paths, int n)
{
	if (!paths || n < 1)
		return -1;
	if (n == 1)
		return nv_clip_add_file(paths[0]);
	/* Build the paths payload (one per line). */
	size_t cap = 0;
	for (int i = 0; i < n; i++)
		if (paths[i] && paths[i][0])
			cap += strlen(paths[i]) + 1;
	if (!cap)
		return -1;
	char *buf = malloc(cap + 1);
	if (!buf)
		return -1;
	size_t off = 0;
	int kept = 0;
	for (int i = 0; i < n; i++) {
		if (!paths[i] || !paths[i][0])
			continue;
		struct stat st;
		if (stat(paths[i], &st) != 0)
			continue;
		off += (size_t)snprintf(buf + off, cap + 1 - off, "%s\n", paths[i]);
		kept++;
	}
	if (!kept) {
		free(buf);
		return -1;
	}
	char lab[NV_CLIP_LABEL_CAP];
	char first[120];
	clip_basename(paths[0], first, sizeof(first));
	snprintf(lab, sizeof(lab), "%s +%d", first, kept - 1);
	int rc = clip_add_common(NV_CLIP_FILE, lab, buf, off);
	free(buf);
	return rc;
}

int nv_clip_add_uri(const char *uri)
{
	if (!uri || !uri[0])
		return -1;
	char lab[NV_CLIP_LABEL_CAP];
	snprintf(lab, sizeof(lab), "%s", uri);
	clip_label_sanitize(lab);
	return clip_add_common(NV_CLIP_URI, lab, uri, strlen(uri));
}

int nv_clip_remove(int idx)
{
	struct clip_ent e;
	if (clip_entry_at(idx, &e) != 0)
		return -1;
	return clip_remove_seq(e.seq);
}

void nv_clip_clear(void)
{
	clip_ensure_migrated();
	struct clip_ent ents[CLIP_MAX_LOAD];
	int n = clip_load(ents, CLIP_MAX_LOAD);
	for (int i = 0; i < n; i++)
		clip_delete_entry_files(ents[i].seq, ents[i].kind);
	char p[1024];
	clip_index_path(p, sizeof(p));
	unlink(p);
	clip_sync_legacy();
}

/* ---- UTF-8 text selection & edit actions ---- */

static int sel_codepoint_len(unsigned char c)
{
	if (c >= 0xF0) return 4;
	if (c >= 0xE0) return 3;
	if (c >= 0xC0) return 2;
	return 1;
}

static int sel_is_word_char(const char *cp, int n)
{
	if (n > 1)
		return 1;   /* any non-ASCII UTF-8 letter (Vietnamese, etc.) */
	unsigned char c = (unsigned char)cp[0];
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
	       (c >= '0' && c <= '9') || c == '_' || c == '-' || c >= 0x80;
}

int nv_clip_utf8_next(const char *buf, size_t len, int pos)
{
	if (!buf || pos < 0)
		return 0;
	if ((size_t)pos >= len)
		return (int)len;
	int e = pos + sel_codepoint_len((unsigned char)buf[pos]);
	return (size_t)e > len ? (int)len : e;
}

int nv_clip_utf8_prev(const char *buf, int pos)
{
	if (!buf || pos <= 0)
		return 0;
	int p = pos - 1;
	while (p > 0 && (((unsigned char)buf[p] & 0xC0) == 0x80))
		p--;
	return p;
}

int nv_clip_word_range(const char *buf, size_t len, int pos, int *a, int *b)
{
	if (!buf || !a || !b || !len)
		return -1;
	if (pos < 0) pos = 0;
	if ((size_t)pos > len) pos = (int)len;
	while (pos > 0 && (((unsigned char)buf[pos] & 0xC0) == 0x80))
		pos--;
	int s = pos, e = pos;
	while (s > 0) {
		int p = nv_clip_utf8_prev(buf, s);
		char cp[5];
		int cl = s - p;
		if (cl > 4) break;
		memcpy(cp, buf + p, (size_t)cl);
		if (!sel_is_word_char(cp, cl))
			break;
		s = p;
	}
	while (e < (int)len) {
		int n = nv_clip_utf8_next(buf, len, e);
		char cp[5];
		int cl = n - e;
		if (cl > 4) break;
		memcpy(cp, buf + e, (size_t)cl);
		if (!sel_is_word_char(cp, cl))
			break;
		e = n;
	}
	if (e <= s) {
		s = pos;
		e = nv_clip_utf8_next(buf, len, pos);
	}
	*a = s;
	*b = e;
	return 0;
}

int nv_clip_line_range(const char *buf, size_t len, int pos, int *a, int *b)
{
	if (!buf || !a || !b)
		return -1;
	if (pos < 0) pos = 0;
	if ((size_t)pos > len) pos = (int)len;
	int s = pos, e = pos;
	while (s > 0 && buf[s - 1] != '\n' && buf[s - 1] != '\r')
		s--;
	while (e < (int)len && buf[e] != '\n' && buf[e] != '\r')
		e++;
	*a = s;
	*b = e;
	return 0;
}

int nv_clip_sel_copy(const char *buf, int a, int b)
{
	if (!buf || a < 0 || b <= a)
		return -1;
	size_t len = strlen(buf);
	if ((size_t)b > len)
		b = (int)len;
	if (b <= a)
		return -1;
	size_t n = (size_t)(b - a);
	char *tmp = (char *)malloc(n + 1);
	if (!tmp)
		return -1;
	memcpy(tmp, buf + a, n);
	tmp[n] = 0;
	int rc = nv_clip_add_text(tmp);
	free(tmp);
	return rc;
}

int nv_clip_sel_replace(char *buf, int *len, int cap, int a, int b,
			const char *ins)
{
	if (!buf || !len || cap < 1 || a < 0 || b < a)
		return -1;
	if (*len < 0) *len = 0;
	if ((size_t)*len >= (size_t)cap) *len = cap - 1;
	if (a > *len) a = *len;
	if (b > *len) b = *len;
	size_t insn = ins ? strlen(ins) : 0;
	int room = cap - 1 - (*len - (b - a));
	if ((int)insn > room)
		insn = (size_t)room;
	/* Never leave a truncated UTF-8 tail. */
	while (insn > 0 && (((unsigned char)ins[insn] & 0xC0) == 0x80))
		insn--;
	int newlen = *len - (b - a) + (int)insn;
	memmove(buf + a + insn, buf + b, (size_t)(*len - b) + 1);
	if (insn)
		memcpy(buf + a, ins, insn);
	buf[newlen] = 0;
	*len = newlen;
	return 0;
}

int nv_clip_sel_action(int action, char *buf, int *len, int cap,
		       int *a, int *b)
{
	if (!buf || !len || !a || !b || cap < 1)
		return -1;
	if (*len < 0) *len = 0;
	if ((size_t)*len >= (size_t)cap) *len = cap - 1;
	if (*a < 0) *a = 0;
	if (*b < *a) *b = *a;
	if (*b > *len) *b = *len;
	if (action == NV_CLIP_SEL_ALL) {
		*a = 0;
		*b = *len;
		return 0;
	}
	if (action == NV_CLIP_SEL_COPY)
		return nv_clip_sel_copy(buf, *a, *b);
	if (action == NV_CLIP_SEL_CUT) {
		if (nv_clip_sel_copy(buf, *a, *b) != 0)
			return -1;
		return nv_clip_sel_replace(buf, len, cap, *a, *b, NULL);
	}
	if (action == NV_CLIP_SEL_PASTE) {
		static char paste[8192];
		if (!nv_clip_latest_text(paste, sizeof(paste)) || !paste[0])
			return -1;
		return nv_clip_sel_replace(buf, len, cap, *a, *b, paste);
	}
	return -1;
}
