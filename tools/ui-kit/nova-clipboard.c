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
#include <time.h>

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

/* Cut marker for entry `seq` (empty file; presence = cut selection). */
static void clip_marker_path(char *out, size_t n, long long seq)
{
	snprintf(out, n, "%s/clipboard.d/%lld.cut", clip_base(), seq);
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
	clip_marker_path(p, sizeof(p), seq);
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

/* Add FILE/IMAGE paths as a cut (move) or copy selection.  The on-disk index
 * keeps its old three-field format; the mode lives in a `<seq>.cut` marker
 * file next to the payload, so this stays compatible with readers that only
 * know the copy semantics. */
int nv_clip_add_files_mode(const char *const *paths, int n, int cut)
{
	int rc = nv_clip_add_files(paths, n);
	if (rc != 0)
		return rc;
	struct clip_ent ents[CLIP_MAX_LOAD];
	if (clip_load(ents, CLIP_MAX_LOAD) < 1)
		return rc;
	char p[1024];
	clip_marker_path(p, sizeof(p), ents[0].seq);
	if (cut) {
		FILE *f = fopen(p, "w");
		if (!f)
			return -1;
		fclose(f);
	} else {
		unlink(p);
	}
	return rc;
}

int nv_clip_mode(int idx)
{
	struct clip_ent e;
	if (clip_entry_at(idx, &e) != 0)
		return NV_CLIP_MODE_COPY;
	if (e.kind != NV_CLIP_FILE && e.kind != NV_CLIP_IMAGE)
		return NV_CLIP_MODE_COPY;
	char p[1024];
	clip_marker_path(p, sizeof(p), e.seq);
	struct stat st;
	return (stat(p, &st) == 0) ? NV_CLIP_MODE_CUT : NV_CLIP_MODE_COPY;
}

/* ---- system-wide trigger channel (see nova-clipboard.h) ---------------- */

static void clip_cmd_path(char *out, size_t n)
{
	snprintf(out, n, "%s/clipboard.d/cmd", clip_base());
}

int nv_clip_request(int action)
{
	if (action < NV_CLIP_ACT_COPY || action > NV_CLIP_ACT_SELECT_ALL)
		return -1;
	if (clip_ensure_dir() != 0)
		return -1;
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	char p[1024], tmp[1088];
	clip_cmd_path(p, sizeof(p));
	snprintf(tmp, sizeof(tmp), "%s.tmp", p);
	FILE *f = fopen(tmp, "wb");
	if (!f)
		return -1;
	/* id keeps a repeated request distinguishable from the one before it */
	int rc = fprintf(f, "%lld.%ld\t%d\n",
			 (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000,
			 (long)getpid(), action) > 0 ? 0 : -1;
	if (fclose(f) != 0)
		rc = -1;
	if (rc == 0 && rename(tmp, p) != 0)
		rc = -1;
	if (rc != 0)
		unlink(tmp);
	return rc;
}

int nv_clip_take_request(void)
{
	char p[1024];
	clip_cmd_path(p, sizeof(p));
	struct stat st;
	if (stat(p, &st) != 0)
		return 0;
	struct timespec now;
	clock_gettime(CLOCK_REALTIME, &now);
	/* a request nobody consumed within 5 s is stale (no app had focus) */
	long age = (long)(now.tv_sec - st.st_mtime);
	if (age > 5) {
		unlink(p);
		return 0;
	}
	FILE *f = fopen(p, "rb");
	if (!f) {
		unlink(p);
		return 0;
	}
	char buf[128] = { 0 };
	size_t got = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	unlink(p);
	if (got == 0)
		return 0;
	char *tab = strchr(buf, '	');
	if (!tab)
		return 0;
	int action = atoi(tab + 1);
	return (action >= NV_CLIP_ACT_COPY && action <= NV_CLIP_ACT_SELECT_ALL) ? action : 0;
}

/* Make entry `idx` the newest clipboard item (the Win+V "pick" behaviour).
 * The original entry stays in the history; apps then paste the front one. */
int nv_clip_promote(int idx)
{
	struct clip_ent e;
	if (clip_entry_at(idx, &e) != 0)
		return -1;
	if (e.kind == NV_CLIP_TEXT) {
		char buf[65536];
		if (nv_clip_text(idx, buf, sizeof(buf)) < 0 || !buf[0])
			return -1;
		return nv_clip_add_text(buf);
	}
	if (e.kind == NV_CLIP_URI) {
		char buf[4096];
		if (nv_clip_text(idx, buf, sizeof(buf)) < 0 || !buf[0])
			return -1;
		return nv_clip_add_uri(buf);
	}
	if (e.kind == NV_CLIP_FILE || e.kind == NV_CLIP_IMAGE) {
		char buf[16384];
		if (nv_clip_paths(idx, buf, sizeof(buf)) != 0)
			return -1;
		const char *list[256];
		int n = 0;
		char *line = buf;
		while (line && *line && n < 256) {
			char *nl = strchr(line, '\n');
			if (nl)
				*nl = 0;
			size_t l = strlen(line);
			while (l && (line[l - 1] == '\r'))
				line[--l] = 0;
			if (*line)
				list[n++] = line;
			line = nl ? nl + 1 : NULL;
		}
		if (n < 1)
			return -1;
		return nv_clip_add_files(list, n);
	}
	return -1;
}
