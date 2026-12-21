/* Home-screen folder containers.
 *
 * A folder is a line-separated list of app ids in
 * /opt/state/folders/<name>.list; an optional 4-digit PIN hash lives in
 * /opt/state/folders/<name>.pin (sha256 hex, the same format as the lock
 * screen). Folders with a PIN are drawn frosted and ask for the PIN before
 * opening.
 */
#include "shell_vq.h"
#include "screens.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <unistd.h>

#define FOLDER_DIR "/opt/state/folders"
#define FOLDER_MAX 16

struct folder {
    char name[48];
    char ids[16][32];
    int n;
    int locked;
};

static struct folder folders[FOLDER_MAX];
static int nfolders;

static void folder_load(void)
{
    nfolders = 0;
    DIR *d = opendir(FOLDER_DIR);
    if(!d)
        return;
    struct dirent *de;
    while((de = readdir(d)) && nfolders < FOLDER_MAX) {
        const char *dot = strrchr(de->d_name, '.');
        if(!dot || strcmp(dot, ".list"))
            continue;
        struct folder *fo = &folders[nfolders];
        memset(fo, 0, sizeof(*fo));
        snprintf(fo->name, sizeof(fo->name), "%.*s", (int)(dot - de->d_name), de->d_name);
        char path[256];
        snprintf(path, sizeof(path), "%s/%s", FOLDER_DIR, de->d_name);
        FILE *f = fopen(path, "r");
        if(!f)
            continue;
        char line[64];
        while(fo->n < 16 && fgets(line, sizeof(line), f)) {
            char *nl = strchr(line, '\n');
            if(nl) *nl = 0;
            if(line[0]) snprintf(fo->ids[fo->n++], 32, "%s", line);
        }
        fclose(f);
        snprintf(path, sizeof(path), "%s/%s.pin", FOLDER_DIR, fo->name);
        fo->locked = access(path, F_OK) == 0;
        nfolders++;
    }
    closedir(d);
}

int vq_folder_count(void)
{
    folder_load();
    return nfolders;
}

const char *vq_folder_name(int i)
{
    return i >= 0 && i < nfolders ? folders[i].name : "";
}
int vq_folder_locked(int i)
{
    return i >= 0 && i < nfolders ? folders[i].locked : 0;
}
int vq_folder_apps(int i, const char *ids[], int max)
{
    if(i < 0 || i >= nfolders) return 0;
    int n = folders[i].n < max ? folders[i].n : max;
    static char store[16][32];
    for(int k = 0; k < n; k++) {
        snprintf(store[k], sizeof(store[k]), "%s", folders[i].ids[k]);
        ids[k] = store[k];
    }
    return n;
}

int vq_app_in_folder(int ai)
{
    folder_load();
    if(ai < 0 || ai >= napps) return -1;
    for(int i = 0; i < nfolders; i++)
        for(int k = 0; k < folders[i].n; k++)
            if(!strcmp(folders[i].ids[k], apps[ai].id))
                return i;
    return -1;
}

static void folder_write(const char *name)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s.list", FOLDER_DIR, name);
    FILE *f = fopen(path, "w");
    if(!f) return;
    for(int i = 0; i < nfolders; i++) {
        if(strcmp(folders[i].name, name)) continue;
        for(int k = 0; k < folders[i].n; k++)
            fprintf(f, "%s\n", folders[i].ids[k]);
    }
    fclose(f);
}

int vq_folder_create(int ai, int aj)
{
    mkdir(FOLDER_DIR, 0755);
    char name[48];
    int n = 1;
    folder_load();
    char path[256];
    do {
        snprintf(name, sizeof(name), "Thùng chứa %d", n++);
        snprintf(path, sizeof(path), "%s/%s.list", FOLDER_DIR, name);
    } while(access(path, F_OK) == 0 && n < 100);
    FILE *f = fopen(path, "w");
    if(!f) return -1;
    fprintf(f, "%s\n%s\n", apps[ai].id, apps[aj].id);
    fclose(f);
    vq_home_layout_invalidate();
    shell_toast("Đã tạo %s", name);
    return 0;
}

int vq_folder_add(int fi, int ai)
{
    if(fi < 0 || fi >= nfolders || ai < 0 || ai >= napps) return -1;
    if(folders[fi].n >= 16) return -1;
    snprintf(folders[fi].ids[folders[fi].n++], 32, "%s", apps[ai].id);
    folder_write(folders[fi].name);
    vq_home_layout_invalidate();
    return 0;
}

int vq_folder_remove_app(int fi, int ai)
{
    if(fi < 0 || fi >= nfolders || ai < 0 || ai >= napps) return -1;
    for(int k = 0; k < folders[fi].n; k++) {
        if(strcmp(folders[fi].ids[k], apps[ai].id)) continue;
        for(int j = k; j < folders[fi].n - 1; j++)
            memcpy(folders[fi].ids[j], folders[fi].ids[j + 1], 32);
        folders[fi].n--;
        if(folders[fi].n == 0) {
            char p[256];
            snprintf(p, sizeof(p), "%s/%s.list", FOLDER_DIR, folders[fi].name);
            unlink(p);
            snprintf(p, sizeof(p), "%s/%s.pin", FOLDER_DIR, folders[fi].name);
            unlink(p);
        } else {
            folder_write(folders[fi].name);
        }
        vq_home_layout_invalidate();
        return 0;
    }
    return -1;
}

int vq_folder_remove_id(const char *id)
{
    if(!id || !*id) return -1;
    folder_load();
    int changed = 0;
    for(int fi = nfolders - 1; fi >= 0; fi--) {
        int k = 0;
        while(k < folders[fi].n && strcmp(folders[fi].ids[k], id)) k++;
        if(k >= folders[fi].n) continue;
        for(int j = k; j < folders[fi].n - 1; j++)
            memcpy(folders[fi].ids[j], folders[fi].ids[j + 1], 32);
        folders[fi].n--;
        if(folders[fi].n == 0) {
            char p[256];
            snprintf(p, sizeof(p), "%s/%s.list", FOLDER_DIR, folders[fi].name);
            unlink(p);
            snprintf(p, sizeof(p), "%s/%s.pin", FOLDER_DIR, folders[fi].name);
            unlink(p);
        } else {
            folder_write(folders[fi].name);
        }
        changed = 1;
    }
    if(changed) vq_home_layout_invalidate();
    return changed;
}

int vq_folder_dissolve(int fi)
{
    if(fi < 0 || fi >= nfolders) return -1;
    char p[256];
    snprintf(p, sizeof(p), "%s/%s.list", FOLDER_DIR, folders[fi].name);
    unlink(p);
    snprintf(p, sizeof(p), "%s/%s.pin", FOLDER_DIR, folders[fi].name);
    unlink(p);
    vq_home_layout_invalidate();
    return 0;
}

/* ---------- PIN ---------- */
int vq_folder_pin_set(int fi)
{
    return fi >= 0 && fi < nfolders && folders[fi].locked;
}

void vq_folder_set_pin(int fi, const char *pin)
{
    if(fi < 0 || fi >= nfolders) return;
    char path[256];
    snprintf(path, sizeof(path), "%s/%s.pin", FOLDER_DIR, folders[fi].name);
    if(!pin || !pin[0]) {
        unlink(path);
        folders[fi].locked = 0;
        shell_toast("Đã bỏ mật khẩu thùng chứa");
        return;
    }
    char cmd[160], hex[80] = "";
    snprintf(cmd, sizeof(cmd), "printf %%s '%s' | sha256sum", pin);
    FILE *p = popen(cmd, "r");
    if(p) {
        if(fgets(hex, sizeof(hex), p)) {
            char *sp = strchr(hex, ' ');
            if(sp) *sp = 0;
        }
        pclose(p);
    }
    FILE *f = fopen(path, "w");
    if(f && hex[0]) {
        fprintf(f, "%s\n", hex);
        fclose(f);
        folders[fi].locked = 1;
    } else if(f) {
        fclose(f);
        unlink(path);
    }
    shell_toast("Đã đặt mật khẩu thùng chứa");
}

int vq_folder_check_pin(int fi, const char *pin)
{
    if(fi < 0 || fi >= nfolders) return 0;
    char path[256];
    snprintf(path, sizeof(path), "%s/%s.pin", FOLDER_DIR, folders[fi].name);
    FILE *f = fopen(path, "r");
    if(!f) return 1;
    char want[80] = "";
    if(!fgets(want, sizeof(want), f)) { fclose(f); return 0; }
    fclose(f);
    char *nl = strchr(want, '\n');
    if(nl) *nl = 0;

    char cmd[160], hex[80] = "";
    snprintf(cmd, sizeof(cmd), "printf %%s '%s' | sha256sum", pin);
    FILE *p = popen(cmd, "r");
    if(p) {
        if(fgets(hex, sizeof(hex), p)) {
            char *sp = strchr(hex, ' ');
            if(sp) *sp = 0;
        }
        pclose(p);
    }
    return hex[0] && !strcmp(hex, want);
}

/* ---------- open / unlock ---------- */
int vq_folder_open = -1;
int vq_folder_unlocked;

void vq_folder_tap(vqe_node_t *n, void *u)
{
    (void)n;
    int fi = (int)(intptr_t)u;
    vq_folder_open = fi;
    vq_folder_unlocked = !vq_folder_locked(fi);
    shell_screen = S_FOLDER;
    shell_dirty = 1;
}

/* Rename a folder: both the app list and the PIN file move. */
int vq_folder_rename(int fi, const char *newname)
{
    if(fi < 0 || fi >= nfolders)
        return -1;
    char nn[48];
    snprintf(nn, sizeof(nn), "%s", newname ? newname : "");
    char *s = nn;
    while(*s == ' ') s++;
    size_t l = strlen(s);
    while(l && s[l - 1] == ' ') s[--l] = 0;
    if(!s[0] || strchr(s, '/') || strstr(s, ".."))
        return -1;
    if(!strcmp(s, folders[fi].name))
        return 0;
    char oldn[48];
    snprintf(oldn, sizeof(oldn), "%s", folders[fi].name);
    char a[256], b[256];
    snprintf(a, sizeof(a), "%s/%s.list", FOLDER_DIR, folders[fi].name);
    snprintf(b, sizeof(b), "%s/%s.list", FOLDER_DIR, s);
    if(rename(a, b) != 0)
        return -1;
    snprintf(a, sizeof(a), "%s/%s.pin", FOLDER_DIR, folders[fi].name);
    snprintf(b, sizeof(b), "%s/%s.pin", FOLDER_DIR, s);
    rename(a, b);
    snprintf(folders[fi].name, sizeof(folders[fi].name), "%s", s);
    vq_home_layout_folder_renamed(oldn, s);
    return 0;
}

/* ---------- home-screen folder widgets (pinned, ordered) ---------- */

#define WIDGET_FOLDERS_FILE "/opt/state/home_widget_folders"
#define WIDGET_FOLDERS_MAX 3

static void widget_folders_write(int *idxs, int n)
{
    FILE *f = fopen(WIDGET_FOLDERS_FILE, "w");
    if(!f) return;
    for(int i = 0; i < n; i++)
        if(idxs[i] >= 0 && idxs[i] < nfolders)
            fprintf(f, "%s\n", folders[idxs[i]].name);
    fclose(f);
}

/* Pinned folder indices in display order. With no state file, the legacy
 * single-widget switch (home_widget_folder) pins the first folder, which
 * is exactly what the old single folder widget showed. */
int vq_folder_widget_list(int *out, int max)
{
    folder_load();
    FILE *f = fopen(WIDGET_FOLDERS_FILE, "r");
    if(!f) {
        if(nfolders > 0 && nv_read_int("/opt/state/home_widget_folder", 0)) {
            out[0] = 0;
            return 1;
        }
        return 0;
    }
    int n = 0;
    char line[64];
    while(n < max && fgets(line, sizeof(line), f)) {
        char *nl = strchr(line, '\n');
        if(nl) *nl = 0;
        if(!line[0]) continue;
        for(int i = 0; i < nfolders; i++) {
            if(!strcmp(folders[i].name, line)) {
                int dup = 0;
                for(int k = 0; k < n; k++)
                    if(out[k] == i) dup = 1;
                if(!dup) out[n++] = i;
                break;
            }
        }
    }
    fclose(f);
    return n;
}

int vq_folder_widget_is_pinned(int fi)
{
    int list[FOLDER_MAX];
    int n = vq_folder_widget_list(list, FOLDER_MAX);
    for(int i = 0; i < n; i++)
        if(list[i] == fi) return 1;
    return 0;
}

/* Returns 1 = pinned now, 0 = unpinned now, -1 = refused (list full). */
int vq_folder_widget_toggle(int fi)
{
    if(fi < 0 || fi >= nfolders) return -1;
    int list[FOLDER_MAX];
    int n = vq_folder_widget_list(list, FOLDER_MAX);
    for(int i = 0; i < n; i++) {
        if(list[i] == fi) {
            for(int k = i; k < n - 1; k++) list[k] = list[k + 1];
            widget_folders_write(list, n - 1);
            return 0;
        }
    }
    if(n >= WIDGET_FOLDERS_MAX) return -1;
    list[n++] = fi;
    widget_folders_write(list, n);
    FILE *f = fopen("/opt/state/home_widget_folder", "w");
    if(f) { fprintf(f, "1\n"); fclose(f); }
    return 1;
}

void vq_folder_widget_save_order(int *idxs, int n)
{
    widget_folders_write(idxs, n);
}

/* Folder indices sorted by name, for the picker list. */
static int folder_name_cmp(const void *a, const void *b)
{
    int ia = *(const int *)a, ib = *(const int *)b;
    return strcmp(folders[ia].name, folders[ib].name);
}

int vq_folder_sorted(int *out, int max)
{
    folder_load();
    int n = nfolders < max ? nfolders : max;
    for(int i = 0; i < n; i++) out[i] = i;
    qsort(out, n, sizeof(int), folder_name_cmp);
    return n;
}
