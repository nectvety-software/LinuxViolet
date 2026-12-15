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
    do {
        snprintf(name, sizeof(name), "Thùng chứa %d", n++);
    } while(access(name, F_OK) == 0 && n < 100);
    char path[256];
    snprintf(path, sizeof(path), "%s/%s.list", FOLDER_DIR, name);
    FILE *f = fopen(path, "w");
    if(!f) return -1;
    fprintf(f, "%s\n%s\n", apps[ai].id, apps[aj].id);
    fclose(f);
    shell_toast("Đã tạo %s", name);
    return 0;
}

int vq_folder_add(int fi, int ai)
{
    if(fi < 0 || fi >= nfolders || ai < 0 || ai >= napps) return -1;
    if(folders[fi].n >= 16) return -1;
    snprintf(folders[fi].ids[folders[fi].n++], 32, "%s", apps[ai].id);
    folder_write(folders[fi].name);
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
        return 0;
    }
    return -1;
}

int vq_folder_dissolve(int fi)
{
    if(fi < 0 || fi >= nfolders) return -1;
    char p[256];
    snprintf(p, sizeof(p), "%s/%s.list", FOLDER_DIR, folders[fi].name);
    unlink(p);
    snprintf(p, sizeof(p), "%s/%s.pin", FOLDER_DIR, folders[fi].name);
    unlink(p);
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
    char a[256], b[256];
    snprintf(a, sizeof(a), "%s/%s.list", FOLDER_DIR, folders[fi].name);
    snprintf(b, sizeof(b), "%s/%s.list", FOLDER_DIR, s);
    if(rename(a, b) != 0)
        return -1;
    snprintf(a, sizeof(a), "%s/%s.pin", FOLDER_DIR, folders[fi].name);
    snprintf(b, sizeof(b), "%s/%s.pin", FOLDER_DIR, s);
    rename(a, b);
    snprintf(folders[fi].name, sizeof(folders[fi].name), "%s", s);
    return 0;
}
