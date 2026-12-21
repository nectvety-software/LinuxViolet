#include "shell_vq.h"
#include "screens.h"
#include "nova-status.h"

#include <math.h>
#include <dirent.h>
#include <unistd.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>

/* icon drag state (functions at the end of the file) */
int home_drag_ai = -1, home_drag_x, home_drag_y;
static int home_edit_mode;
static int home_edit_jiggle_bucket = -1;
static int home_drag_item = -1;
static int home_drag_target_valid;
static int home_drag_target_page, home_drag_target_row, home_drag_target_col;
static int home_drag_merge_ready;
static int home_drag_hover_item = -1;
static int drag_edge_dir;
#define HOME_DOCK_SLOTS 4
#define HOME_DOCK_PLACEHOLDER (-2)
static int home_drag_from_dock;
static int home_drag_dock_orig = -1;
static int home_drag_dock_over;
static int home_drag_dock_slot = -1;
static int home_drag_dock_swap = -1;
static int home_drag_dock_snap[HOME_DOCK_SLOTS] = { -1, -1, -1, -1 };
static int home_drag_dock_preview[HOME_DOCK_SLOTS] = { -1, -1, -1, -1 };
static void home_jiggle_offset(int idx, int *dx, int *dy);
static int64_t home_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* folder-widget drag state (functions near the icon-drag section below;
 * declared here because vq_build_home already reads them) */
static int wid_drag_pos = -1, wid_drag_y, wid_drag_off;
static int wid_drag_order[16], wid_drag_n;
static void home_layout_remove_key(const char *key);

static vqe_node_t *wall(vqe_node_t *root)
{
    int w = 0, h = 0;
    const uint32_t *px = vq_wall_cover(0, &w, &h);
    if(px) {
        vqe_node_t *img = vqe_image_opaque(root, px, w, h);
        if(img) vq_box(img, 0, 0, SW(), SH());
    }
    return root;
}

static vqe_node_t *wall_dim(vqe_node_t *root, int opa)
{
    int w = 0, h = 0;
    const uint32_t *px = vq_wall_cover(opa, &w, &h);
    if(px) {
        vqe_node_t *img = vqe_image_opaque(root, px, w, h);
        if(img) vq_box(img, 0, 0, SW(), SH());
    }
    return root;
}

/* ---------- lock ---------- */
vqe_node_t *vq_build_lock(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    int side = SW() < SH() ? SW() : SH();
    int u = side / 360;
    if(u < 1) u = 1;

    /* PIN/Face ID lock uses the light keypad template; no PIN keeps the
     * wallpaper lock with flashlight/camera shortcuts. */
    if(vq_lock_pin_set()) {
        vq_light_bg(root);
        vq_status_bar_lock_light(root);
        char t[16], d[64];
        shell_clock_str(t, sizeof(t));
        shell_date_str(d, sizeof(d));
        int top = nv_status_height() + 10 * u;
        vqe_node_t *clk = vq_lab(root, t, 72 * u, C(0x161616), VQE_TEXT_LEFT);
        vq_text_in(clk, 24 * u, top, SW() - 48 * u, 84 * u, VQE_TEXT_LEFT);
        vqe_node_t *date = vq_lab(root, d, 14 * u, C(0x6E6E6E), VQE_TEXT_LEFT);
        vq_text_in(date, 24 * u, top + 84 * u, SW() - 48 * u, 22 * u,
                   VQE_TEXT_LEFT);
        if(nv_read_int("/opt/state/dual_clock", 0)) {
            time_t nowt = time(NULL);
            struct tm g;
            gmtime_r(&nowt, &g);
            char t2[32];
            snprintf(t2, sizeof(t2), "%02d:%02d UTC", g.tm_hour, g.tm_min);
            vqe_node_t *c2 = vq_lab(root, t2, 12 * u, C(0x868686), VQE_TEXT_LEFT);
            vq_text_in(c2, 24 * u, top + 108 * u, SW() - 48 * u, 20 * u,
                       VQE_TEXT_LEFT);
        }
        if(vq_faceid_lock_active())
            vq_faceid_lock_layer(root);
        else
            vq_pin_lock_layer(root);
        int lbar_w = vq_hw(134), lbar_h = vq_hh(5);
        if(lbar_h < 3) lbar_h = 3;
        vq_fill(root, SW() / 2 - lbar_w / 2, SH() - vq_hh(8) - lbar_h,
                lbar_w, lbar_h, C(0x1A1A1A), 180, lbar_h / 2);
        vq_toast(root);
        return root;
    }

    wall(root);
    vq_status_bar_lock(root);

    char t[16], d[64];
    shell_clock_str(t, sizeof(t));
    shell_date_str(d, sizeof(d));

    int top = nv_status_height() + 20 * u;
    vqe_node_t *clk = vq_lab(root, t, 80 * u, P->ink, VQE_TEXT_LEFT);
    vq_text_in(clk, 24 * u, top, SW() - 48 * u, 92 * u, VQE_TEXT_LEFT);

    vqe_node_t *date = vq_lab(root, d, 15 * u, P->ink2, VQE_TEXT_LEFT);
    vq_text_in(date, 24 * u, top + 92 * u, SW() - 48 * u, 22 * u,
               VQE_TEXT_LEFT);

    /* Optional second clock (UTC) under the main one. */
    if(nv_read_int("/opt/state/dual_clock", 0)) {
        time_t nowt = time(NULL);
        struct tm g;
        gmtime_r(&nowt, &g);
        char t2[32];
        snprintf(t2, sizeof(t2), "%02d:%02d UTC", g.tm_hour, g.tm_min);
        vqe_node_t *c2 = vq_lab(root, t2, 13 * u, P->ink3, VQE_TEXT_LEFT);
        vq_text_in(c2, 24 * u, top + 118 * u, SW() - 48 * u, 20 * u,
                   VQE_TEXT_LEFT);
    }

    vqe_color_t chip = shell_theme_dark ? C(0x000000) : C(0xFFFFFF);
    int chip_opa = shell_theme_dark ? 90 : 150;
    int sz = 56 * u;
    int sy = SH() - 100 * u;
    int lx = 20 * u;
    int rx = SW() - 20 * u - sz;

    vq_fill(root, lx, sy, sz, sz, chip, chip_opa, sz / 2);
    vq_icon(root, shell_icon_cp("flashlight"), lx + (sz - 28 * u) / 2,
            sy + (sz - 28 * u) / 2, 28 * u,
            torch_on() ? P->accent : P->ink);
    vqe_node_t *lh = vq_nd(root);
    vq_box(lh, lx, sy, sz, sz);
    lh->style.radius = sz / 2;
    vqe_node_set_tap(lh, vq_action, (void *)(intptr_t)A_TORCH);

    vq_fill(root, rx, sy, sz, sz, chip, chip_opa, sz / 2);
    vq_icon(root, shell_icon_cp("camera"), rx + (sz - 28 * u) / 2,
            sy + (sz - 28 * u) / 2, 28 * u, P->ink);
    vqe_node_t *rh = vq_nd(root);
    vq_box(rh, rx, sy, sz, sz);
    rh->style.radius = sz / 2;
    vqe_node_set_tap(rh, vq_action, (void *)(intptr_t)A_CAMERA);

    vqe_node_t *hint = vq_lab(root, "Vuốt lên để mở khóa", 13 * u, P->ink2,
                              VQE_TEXT_CENTER);
    vq_text_in(hint, 0, SH() - 146 * u, SW(), 20 * u, VQE_TEXT_CENTER);

    int lbar_w = vq_hw(134), lbar_h = vq_hh(5);
    if(lbar_h < 3) lbar_h = 3;
    vq_fill(root, SW() / 2 - lbar_w / 2, SH() - vq_hh(8) - lbar_h,
            lbar_w, lbar_h, P->ink, 200, lbar_h / 2);

    vq_toast(root);
    return root;
}

/* ---------- home items: ungrouped apps, then folder tiles ---------- */
static int item_ai[MAX_APPS];
static int home_nitems;
static int folder_base;

/* Apps removed from Home ("Xóa khỏi Màn hình chính") stay installed in
 * /opt/apps and visible in the App Library; their ids live one per line in
 * /opt/state/home_hidden. */
#define HOME_HIDDEN_FILE "/opt/state/home_hidden"
#define HOME_HIDDEN_MAX 128

static int home_hidden_load(char ids[][32], int max)
{
    int n = 0;
    FILE *f = fopen(HOME_HIDDEN_FILE, "r");
    if(!f) return 0;
    char line[96];
    while(n < max && fgets(line, sizeof(line), f)) {
        char *nl = strpbrk(line, "\r\n");
        if(nl) *nl = 0;
        char *st = line;
        while(*st == ' ' || *st == '\t') st++;
        if(!*st) continue;
        int dup = 0;
        for(int i = 0; i < n; i++)
            if(!strcmp(ids[i], st)) { dup = 1; break; }
        if(dup) continue;
        snprintf(ids[n++], 32, "%s", st);
    }
    fclose(f);
    return n;
}

static int home_hidden_write(char ids[][32], int n)
{
    mkdir("/opt/state", 0755);
    FILE *f = fopen(HOME_HIDDEN_FILE ".tmp", "w");
    if(!f) return -1;
    for(int i = 0; i < n; i++) fprintf(f, "%s\n", ids[i]);
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    if(rename(HOME_HIDDEN_FILE ".tmp", HOME_HIDDEN_FILE) != 0) {
        unlink(HOME_HIDDEN_FILE ".tmp");
        return -1;
    }
    return 0;
}

int vq_home_app_hidden(const char *id)
{
    if(!id || !*id) return 0;
    char ids[HOME_HIDDEN_MAX][32];
    int n = home_hidden_load(ids, HOME_HIDDEN_MAX);
    for(int i = 0; i < n; i++)
        if(!strcmp(ids[i], id)) return 1;
    return 0;
}

int vq_home_unhide_app(const char *id)
{
    if(!id || !*id) return -1;
    char ids[HOME_HIDDEN_MAX][32];
    int n = home_hidden_load(ids, HOME_HIDDEN_MAX);
    int out = 0, changed = 0;
    for(int i = 0; i < n; i++) {
        if(!strcmp(ids[i], id)) { changed = 1; continue; }
        if(out != i) snprintf(ids[out], 32, "%s", ids[i]);
        out++;
    }
    if(!changed) return 0;
    if(out == 0) {
        unlink(HOME_HIDDEN_FILE);
    } else if(home_hidden_write(ids, out) != 0) {
        return -1;
    }
    vq_home_layout_invalidate();
    return 0;
}

static void home_dock_drop_app(int ai)
{
    if(ai < 0) return;
    int changed = 0;
    for(int s = 0; s < 4; s++)
        if(dock_idx[s] == ai) { dock_idx[s] = -1; changed = 1; }
    if(changed) shell_dock_save();
}

int vq_home_hide_app(const char *id)
{
    if(!id || !*id || strchr(id, '/')) return -1;
    char ids[HOME_HIDDEN_MAX][32];
    int n = home_hidden_load(ids, HOME_HIDDEN_MAX);
    int found = 0;
    for(int i = 0; i < n; i++)
        if(!strcmp(ids[i], id)) found = 1;
    if(!found && n < HOME_HIDDEN_MAX) {
        snprintf(ids[n++], 32, "%s", id);
        if(home_hidden_write(ids, n) != 0) return -1;
    }
    vq_folder_remove_id(id);
    home_dock_drop_app(app_find(id));
    home_layout_remove_key(id);
    vq_home_layout_invalidate();
    return 0;
}

void vq_home_forget_app(const char *id)
{
    if(!id || !*id) return;
    vq_home_unhide_app(id);
    vq_folder_remove_id(id);
    home_dock_drop_app(app_find(id));
    home_layout_remove_key(id);
    vq_home_layout_invalidate();
}

static int home_dock_slot_of(int ai)
{
    if(ai < 0) return -1;
    for(int s = 0; s < HOME_DOCK_SLOTS; s++)
        if(dock_idx[s] == ai) return s;
    return -1;
}

static void home_items_build(void)
{
    home_nitems = 0;
    char hidden[HOME_HIDDEN_MAX][32];
    int nhidden = home_hidden_load(hidden, HOME_HIDDEN_MAX);
    for(int i = 0; i < napps; i++) {
        int hidden_app = 0;
        for(int k = 0; k < nhidden; k++)
            if(!strcmp(hidden[k], apps[i].id)) { hidden_app = 1; break; }
        if(hidden_app) continue;
        if(vq_app_in_folder(i) < 0 && home_dock_slot_of(i) < 0)
            item_ai[home_nitems++] = i;
    }
    folder_base = home_nitems;
    home_nitems += vq_folder_count();
}

/* ---------- home ---------- */
typedef struct {
    int icon, gap, margin, pitch, first, dock_h, dock_top;
    int cols, rows, per_page, pages;
    int rows0, per_page0, first0, wid_stack;
    int wid_weather, wid_calendar, wid_clock, wid_wallpaper, wid_folder_on, wid_count;
    int wid_folders[16], wid_folder_n;
} home_grid_t;

#define WID_H_DP 118
#define WID_CAP_DP 20

static int hpage_start(const home_grid_t *g, int p)
{
    return p <= 0 ? 0 : g->per_page0 + (p - 1) * g->per_page;
}
static int hpage_cap(const home_grid_t *g, int p)
{
    return p <= 0 ? g->per_page0 : g->per_page;
}
static int hpage_first(const home_grid_t *g, int p)
{
    return p <= 0 ? g->first0 : g->first;
}
static int hpage_rows(const home_grid_t *g, int p)
{
    return p <= 0 ? g->rows0 : g->rows;
}


/* ---------- home layout model: explicit page,row,col per item ---------- */
#define HOME_LAYOUT_FILE "/opt/state/home_layout"
#define HOME_MAX_PAGES 16
#define HOME_MAX_ITEMS (MAX_APPS + 16)

static int item_page[HOME_MAX_ITEMS], item_row[HOME_MAX_ITEMS], item_col[HOME_MAX_ITEMS];
static int home_model_pages = 1;
static int home_model_valid;
static int home_model_napps = -1, home_model_nfolders = -1;
static int home_model_cols, home_model_rows, home_model_rows0, home_model_first0;
static time_t home_model_mtime;
static off_t home_model_size;
static unsigned home_layout_gen;

static void home_model_invalidate(void)
{
    home_model_valid = 0;
    home_layout_gen++;
}

void vq_home_layout_invalidate(void)
{
    home_model_invalidate();
    home_bg_invalidate();
}

void vq_home_layout_folder_renamed(const char *old_name, const char *new_name)
{
    char oldkey[96], newkey[96];
    snprintf(oldkey, sizeof(oldkey), "@folder:%s", old_name ? old_name : "");
    snprintf(newkey, sizeof(newkey), "@folder:%s", new_name ? new_name : "");
    FILE *f = fopen(HOME_LAYOUT_FILE, "r");
    if(f) {
        static char lines[160][256];
        int n = 0;
        while(n < 160 && fgets(lines[n], sizeof(lines[n]), f)) n++;
        fclose(f);
        FILE *o = fopen(HOME_LAYOUT_FILE ".tmp", "w");
        if(o) {
            for(int i = 0; i < n; i++) {
                char *pos = strstr(lines[i], oldkey);
                if(pos) {
                    size_t pre = (size_t)(pos - lines[i]);
                    fwrite(lines[i], 1, pre, o);
                    fputs(newkey, o);
                    fputs(pos + strlen(oldkey), o);
                } else {
                    fputs(lines[i], o);
                }
            }
            fflush(o);
            fclose(o);
            rename(HOME_LAYOUT_FILE ".tmp", HOME_LAYOUT_FILE);
        }
    }
    home_model_invalidate();
    home_bg_invalidate();
}

static void home_layout_remove_key(const char *key)
{
    if(!key || !*key) return;
    FILE *f = fopen(HOME_LAYOUT_FILE, "r");
    if(!f) return;
    static char lines[160][256];
    int n = 0;
    while(n < 160 && fgets(lines[n], sizeof(lines[n]), f)) n++;
    fclose(f);
    FILE *o = fopen(HOME_LAYOUT_FILE ".tmp", "w");
    if(!o) return;
    int changed = 0;
    for(int i = 0; i < n; i++) {
        int p = 0, r = 0, c = 0;
        char k[96] = "";
        if(sscanf(lines[i], "%d %d %d %95[^\n]", &p, &r, &c, k) >= 4) {
            size_t l = strlen(k);
            while(l && (k[l - 1] == ' ' || k[l - 1] == '\t' ||
                        k[l - 1] == '\r' || k[l - 1] == '\n'))
                k[--l] = 0;
            if(!strcmp(k, key)) { changed = 1; continue; }
        }
        fputs(lines[i], o);
    }
    fflush(o);
    fsync(fileno(o));
    fclose(o);
    if(changed)
        rename(HOME_LAYOUT_FILE ".tmp", HOME_LAYOUT_FILE);
    else
        unlink(HOME_LAYOUT_FILE ".tmp");
}

static void home_item_key(int idx, char *out, size_t n)
{
    if(idx < folder_base) {
        snprintf(out, n, "%s", apps[item_ai[idx]].id);
    } else {
        snprintf(out, n, "@folder:%s", vq_folder_name(idx - folder_base));
    }
}

struct home_saved_slot {
    int page, row, col;
    char key[96];
};

static int home_saved_load(struct home_saved_slot *out, int max)
{
    FILE *f = fopen(HOME_LAYOUT_FILE, "r");
    if(!f) return 0;
    int n = 0;
    char line[256];
    while(n < max && fgets(line, sizeof(line), f)) {
        if(line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        int p = 0, r = 0, c = 0;
        char key[96] = "";
        if(sscanf(line, "%d %d %d %95[^\n]", &p, &r, &c, key) < 4) continue;
        size_t l = strlen(key);
        while(l && (key[l - 1] == ' ' || key[l - 1] == '\t' ||
                    key[l - 1] == '\r' || key[l - 1] == '\n'))
            key[--l] = 0;
        if(!key[0]) continue;
        out[n].page = p;
        out[n].row = r;
        out[n].col = c;
        snprintf(out[n].key, sizeof(out[n].key), "%s", key);
        n++;
    }
    fclose(f);
    return n;
}

static int home_cell_valid(const home_grid_t *g, int page, int row, int col)
{
    if(page < 0 || page >= HOME_MAX_PAGES) return 0;
    if(col < 0 || col >= g->cols) return 0;
    if(row < 0 || row >= hpage_rows(g, page)) return 0;
    return 1;
}

static void home_model_build(const home_grid_t *g)
{
    home_items_build();
    for(int i = 0; i < home_nitems; i++) {
        item_page[i] = -1;
        item_row[i] = 0;
        item_col[i] = 0;
    }
    uint64_t occ[HOME_MAX_PAGES];
    memset(occ, 0, sizeof(occ));
    struct home_saved_slot sv[160];
    int nsv = home_saved_load(sv, 160);
    for(int e = 0; e < nsv; e++) {
        if(!home_cell_valid(g, sv[e].page, sv[e].row, sv[e].col)) continue;
        int cell = sv[e].row * g->cols + sv[e].col;
        uint64_t bit = 1ULL << cell;
        if(occ[sv[e].page] & bit) continue;
        for(int i = 0; i < home_nitems; i++) {
            if(item_page[i] >= 0) continue;
            char key[96];
            home_item_key(i, key, sizeof(key));
            if(!strcmp(key, sv[e].key)) {
                item_page[i] = sv[e].page;
                item_row[i] = sv[e].row;
                item_col[i] = sv[e].col;
                occ[sv[e].page] |= bit;
                break;
            }
        }
    }
    for(int i = 0; i < home_nitems; i++) {
        if(item_page[i] >= 0) continue;
        int placed = 0;
        for(int p = 0; p < HOME_MAX_PAGES && !placed; p++) {
            int rows = hpage_rows(g, p);
            for(int r = 0; r < rows && !placed; r++) {
                for(int c = 0; c < g->cols; c++) {
                    int cell = r * g->cols + c;
                    uint64_t bit = 1ULL << cell;
                    if(occ[p] & bit) continue;
                    item_page[i] = p;
                    item_row[i] = r;
                    item_col[i] = c;
                    occ[p] |= bit;
                    placed = 1;
                    break;
                }
            }
        }
    }
    int maxp = 0;
    for(int i = 0; i < home_nitems; i++)
        if(item_page[i] >= maxp) maxp = item_page[i] + 1;
    home_model_pages = maxp > 1 ? maxp : 1;
    home_model_valid = 1;
    home_model_napps = napps;
    home_model_nfolders = vq_folder_count();
    home_model_cols = g->cols;
    home_model_rows = g->rows;
    home_model_rows0 = g->rows0;
    home_model_first0 = g->first0;
    struct stat st;
    if(stat(HOME_LAYOUT_FILE, &st) == 0) {
        home_model_mtime = st.st_mtime;
        home_model_size = st.st_size;
    } else {
        home_model_mtime = 0;
        home_model_size = 0;
    }
}

static void home_model_sync(const home_grid_t *g)
{
    if(home_drag_ai >= 0) return;
    int nf = vq_folder_count();
    struct stat st;
    int have = stat(HOME_LAYOUT_FILE, &st) == 0;
    time_t mt = have ? st.st_mtime : 0;
    off_t sz = have ? st.st_size : 0;
    if(!home_model_valid || home_model_napps != napps ||
       home_model_nfolders != nf || home_model_cols != g->cols ||
       home_model_rows != g->rows || home_model_rows0 != g->rows0 ||
       home_model_first0 != g->first0 || home_model_mtime != mt ||
       home_model_size != sz)
        home_model_build(g);
}
static void home_grid(home_grid_t *g)
{
    memset(g, 0, sizeof(*g));
    g->icon = vq_hw(60);
    g->gap = vq_hw(32);
    /* Columns follow the width; rows follow the remaining height. */
    g->cols = (SW() - vq_hw(32)) / (g->icon + g->gap);
    if(g->cols < 4) g->cols = 4;
    if(g->cols > 8) g->cols = 8;
    g->margin = (SW() - g->cols * g->icon - (g->cols - 1) * g->gap) / 2;
    if(g->margin < vq_hw(12)) g->margin = vq_hw(12);
    g->pitch = vq_hh(107);
    if(g->pitch < g->icon) g->pitch = g->icon;
    g->first = vq_hh(79);
    g->dock_h = vq_hh(82);
    g->dock_top = SH() - vq_hh(20) - g->dock_h;
    g->rows = (g->dock_top - g->first) / g->pitch;
    if(g->rows < 1) g->rows = 1;

    /* User grid from Settings > Màn hình chính (e.g. "5x6"). */
    char gc[16] = "";
    nv_read_str("/opt/state/home_grid", gc, sizeof(gc));
    int uc = 0, ur = 0;
    if(sscanf(gc, "%dx%d", &uc, &ur) == 2 && uc >= 4 && uc <= 8 && ur >= 3 && ur <= 8) {
        g->cols = uc;
        g->rows = ur;
        g->margin = (SW() - g->cols * g->icon - (g->cols - 1) * g->gap) / 2;
        if(g->margin < vq_hw(12)) g->margin = vq_hw(12);
        g->pitch = (g->dock_top - g->first) / g->rows;
        if(g->pitch < g->icon) g->pitch = g->icon;
    }

    /* Widgets span the top of page 0 only (medium-size cards, like the
     * reference). Each kind toggles independently in the widget picker;
     * weather/calendar fall back to the legacy combined switch. */
    int wid_legacy = nv_read_int("/opt/state/home_widgets", 1);
    g->wid_weather = nv_read_int("/opt/state/home_w_weather", wid_legacy);
    g->wid_calendar = nv_read_int("/opt/state/home_w_calendar", wid_legacy);
    g->wid_clock = nv_read_int("/opt/state/home_widget", 0);
    g->wid_wallpaper = nv_read_int("/opt/state/home_w_wallpaper", 0);
    g->wid_folder_on = nv_read_int("/opt/state/home_widget_folder", 0);
    g->wid_folder_n = g->wid_folder_on
        ? vq_folder_widget_list(g->wid_folders, 16) : 0;
    g->wid_count = (g->wid_weather != 0) + (g->wid_calendar != 0) +
                   (g->wid_clock != 0) + (g->wid_wallpaper != 0) +
                   (g->wid_folder_on
                        ? (g->wid_folder_n > 0 ? g->wid_folder_n : 1) : 0);
    g->wid_stack = SDP(g->wid_count * (WID_H_DP + WID_CAP_DP));
    g->first0 = g->first + g->wid_stack;
    g->rows0 = (g->dock_top - g->first0) / g->pitch;
    if(g->rows0 < 1) g->rows0 = 1;
    if(g->rows0 > g->rows) g->rows0 = g->rows;
    g->per_page = g->rows * g->cols;
    g->per_page0 = g->rows0 * g->cols;

    g->per_page = g->rows * g->cols;
    g->per_page0 = g->rows0 * g->cols;
    home_model_sync(g);
    g->pages = home_model_pages;
    if(g->pages < 1) g->pages = 1;
}

int vq_home_pages(void)
{
    home_grid_t g;
    home_grid(&g);
    return g.pages;
}

static uint32_t blend_over(uint32_t dst, uint32_t rgb, int a)
{
    int ia = 255 - a;
    uint32_t r = (((rgb >> 16) & 0xFF) * a + ((dst >> 16) & 0xFF) * ia) / 255;
    uint32_t g = (((rgb >> 8) & 0xFF) * a + ((dst >> 8) & 0xFF) * ia) / 255;
    uint32_t b = ((rgb & 0xFF) * a + (dst & 0xFF) * ia) / 255;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static void bg_rr(uint32_t *dst, int stride, int x, int y, int w, int h,
                  int r, uint32_t rgb, int opa)
{
    if(w <= 0 || h <= 0) return;
    if(r * 2 > w) r = w / 2;
    if(r * 2 > h) r = h / 2;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > SW() ? SW() : x + w;
    int y1 = y + h > SH() ? SH() : y + h;

    for(int yy = y0; yy < y1; yy++) {
        int inset = 0;
        if(r > 0) {
            int dy = -1;
            if(yy < y + r) dy = (y + r) - yy - 1;
            else if(yy >= y + h - r) dy = yy - (y + h - r);
            if(dy >= 0) {
                int d2 = r * r - dy * dy;
                int d = d2 > 0 ? (int)sqrtf((float)d2) : 0;
                inset = r - d;
            }
        }
        int lx = x + inset, rx = x + w - inset;
        if(lx < x0) lx = x0;
        if(rx > x1) rx = x1;
        uint32_t *row = dst + (size_t)yy * (size_t)stride;
        if(opa >= 255) {
            for(int xx = lx; xx < rx; xx++) row[xx] = rgb;
        } else {
            for(int xx = lx; xx < rx; xx++) row[xx] = blend_over(row[xx], rgb, opa);
        }
    }
}

/* Wallpaper with the current page's icon plates pre-blended.
 * Rebuilt only when the page, theme, apps or wallpaper change. */
static uint32_t *home_bg_buf;
static const uint32_t *home_bg_wp;
static int home_bg_w, home_bg_h, home_bg_page = -1, home_bg_napps = -1;
static int home_bg_dark = -1;
static unsigned home_bg_gen;
static int home_bg_dock[4] = { -1, -1, -1, -1 };
static int home_bg_folders = -1;
static int home_bg_first0 = -1, home_bg_per0 = -1;
static unsigned home_bg_layout_gen;

static const uint32_t *home_bg_image(void)
{
    int ww = 0, wh = 0;
    const uint32_t *wp = shell_wallpaper(&ww, &wh);
    if(!wp) return NULL;

    home_grid_t g;
    home_grid(&g);
    int w = SW(), h = SH();
    unsigned gen = shell_wallpaper_generation();

    if(home_bg_buf && home_bg_w == w && home_bg_h == h && home_bg_wp == wp &&
       home_bg_gen == gen &&
       home_bg_layout_gen == home_layout_gen &&
       home_bg_dark == shell_theme_dark && home_bg_page == home_page &&
       home_bg_napps == napps && home_bg_folders == vq_folder_count() &&
       home_bg_first0 == g.first0 && home_bg_per0 == g.per_page0 &&
       memcmp(home_bg_dock, dock_idx, sizeof(home_bg_dock)) == 0)
        return home_bg_buf;

    if(!home_bg_buf || home_bg_w != w || home_bg_h != h) {
        free(home_bg_buf);
        home_bg_buf = (uint32_t *)malloc((size_t)w * (size_t)h * 4);
        if(!home_bg_buf) return NULL;
        home_bg_w = w;
        home_bg_h = h;
    }

    int cw = 0, ch = 0;
    const uint32_t *cov = vq_wall_cover(0, &cw, &ch);
    if(!cov || cw != w || ch != h) return NULL;
    memcpy(home_bg_buf, cov, (size_t)w * (size_t)h * 4);

    int dm = vq_hw(8);

    home_items_build();
    int fy = hpage_first(&g, home_page);
    for(int idx = 0; idx < home_nitems; idx++) {
        if(item_page[idx] != home_page) continue;
        /* Folder tiles draw their own fill; only app plates are baked. */
        if(idx >= folder_base) continue;
        int i = item_ai[idx];
        if(apps[i].icon_tile || vq_app_has_icon(i)) continue;
        int x = g.margin + item_col[idx] * (g.icon + g.gap);
        int y = fy + item_row[idx] * g.pitch;
        unsigned tint = vq_tint(apps[i].name);
        bg_rr(home_bg_buf, w, x, y, g.icon, g.icon,
              g.icon * 22 / 100, 0xFF000000u | tint, 255);
    }

    for(int s = 0; s < 4; s++) {
        int ai = dock_idx[s];
        if(ai < 0 || ai >= napps) continue;
        if(vq_home_app_hidden(apps[ai].id)) continue;
        int cx = dm + (w - 2 * dm) * (2 * s + 1) / 8;
        int cy = g.dock_top + (g.dock_h - g.icon) / 2;
        unsigned tint = vq_tint(apps[ai].name);
        bg_rr(home_bg_buf, w, cx - g.icon / 2, cy, g.icon, g.icon,
              g.icon * 22 / 100, 0xFF000000u | tint, 255);
    }

    memcpy(home_bg_dock, dock_idx, sizeof(home_bg_dock));
    home_bg_wp = wp;
    home_bg_gen = gen;
    home_bg_dark = shell_theme_dark;
    home_bg_page = home_page;
    home_bg_napps = napps;
    home_bg_folders = vq_folder_count();
    home_bg_first0 = g.first0;
    home_bg_per0 = g.per_page0;
    home_bg_layout_gen = home_layout_gen;
    return home_bg_buf;
}

/* Plates are blended into the wallpaper copy; any reorder must drop it. */
void home_bg_invalidate(void)
{
    free(home_bg_buf);
    home_bg_buf = NULL;
    home_bg_page = -1;
    home_bg_folders = -1;
    home_bg_first0 = -1;
    home_bg_per0 = -1;
    home_bg_napps = -1;
    home_bg_layout_gen = ~home_layout_gen;
}

static void home_cell(vqe_node_t *parent, int i, int x, int y, int plate)
{
    const shell_pal_t *P = pal();
    int pm = plate + SDP(8);

    vqe_node_t *cell = vq_nd(parent);
    vq_box(cell, x - SDP(8), y - SDP(8), pm, pm + SDP(44));

    /* Packages with their own icon art are drawn bigger and without the
     * system plate, like a desktop icon. */
    int gsz = (apps[i].icon_tile || vq_app_has_icon(i)) ? plate : plate * 58 / 100;
    vq_app_icon(parent, i, x + (plate - gsz) / 2, y + (plate - gsz) / 2, gsz,
                C(0xFFFFFF));
    vq_app_badge_draw(parent, i, x, y, plate);

    int lpx = SDP(14);
    char lbl[64];
    vq_short_label(apps[i].name, lbl, sizeof(lbl), 12);
    vqe_node_t *l = vq_lab(parent, lbl, lpx, P->ink, VQE_TEXT_CENTER);
    if(l) vq_text_in(l, x - vq_hw(15), y + plate + plate * 4 / 60,
                     plate + vq_hw(30), lpx + SDP(6), VQE_TEXT_CENTER);

    vqe_node_set_tap(cell, vq_app_tap, (void *)(intptr_t)i);
}


static void folder_cell(vqe_node_t *parent, int fi, int x, int y, int plate)
{
    const shell_pal_t *P = pal();
    int pm = plate + SDP(8);
    vqe_node_t *cell = vq_nd(parent);
    vq_box(cell, x - SDP(8), y - SDP(8), pm, pm + SDP(44));

    vq_fill(parent, x, y, plate, plate,
            shell_theme_dark ? C(0x2C2C2E) : C(0xE8EAED), 210,
            plate * 26 / 100);

    const char *ids[4];
    int n = vq_folder_apps(fi, ids, 4);
    int mini = plate * 30 / 100;
    int gap = plate * 8 / 100;
    int ox = x + (plate - (2 * mini + gap)) / 2;
    int oy = y + (plate - (2 * mini + gap)) / 2;
    for(int k = 0; k < n && k < 4; k++) {
        int ai = app_find(ids[k]);
        int mx = ox + (k % 2) * (mini + gap);
        int my = oy + (k / 2) * (mini + gap);
        vq_app_icon(parent, ai, mx, my, mini, P->ink);
    }
    if(vq_folder_locked(fi)) {
        /* frosted cover: contents stay hidden until the PIN is entered */
        vq_fill(parent, x, y, plate, plate, C(0xFFFFFF), 130,
                plate * 26 / 100);
        vq_icon(parent, shell_icon_cp("lock"), x + plate / 2 - SDP(12),
                y + plate / 2 - SDP(12), SDP(24), P->ink);
    }

    int lpx = SDP(14);
    vqe_node_t *l = vq_lab(parent, vq_folder_name(fi), lpx, P->ink,
                           VQE_TEXT_CENTER);
    if(l) vq_text_in(l, x - vq_hw(15), y + plate + plate * 4 / 60,
                     plate + vq_hw(30), lpx + SDP(6), VQE_TEXT_CENTER);

    vqe_node_set_tap(cell, vq_folder_tap, (void *)(intptr_t)fi);
}

/* ---------- home widgets (page 0, medium cards) ---------- */
typedef struct {
    char city[48];
    char cond[64];
    char icon[16];
    int temp, hi, lo, has_temp;
    int nh;
    char ht_time[5][16];
    char ht_icon[5][16];
    int ht_temp[5];
} weather_t;

static void weather_icon_sanitize(char *s)
{
    if(strcmp(s, "sun") && strcmp(s, "cloudy") && strcmp(s, "cloud"))
        snprintf(s, 16, "cloud");
}

/* /opt/state/weather is written by /usr/bin/weather-sync (key=value lines);
 * a plain one-line file is still read as the condition text. */
static void weather_load(weather_t *w)
{
    memset(w, 0, sizeof(*w));
    snprintf(w->icon, sizeof(w->icon), "cloud");
    FILE *f = fopen("/opt/state/weather", "r");
    if(!f) return;
    char line[192];
    while(fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        line[strcspn(line, "\r\n")] = 0;
        if(!eq) {
            if(!w->cond[0])
                snprintf(w->cond, sizeof(w->cond), "%s", line);
            continue;
        }
        *eq = 0;
        const char *val = eq + 1;
        if(!strcmp(line, "CITY")) snprintf(w->city, sizeof(w->city), "%s", val);
        else if(!strcmp(line, "COND")) snprintf(w->cond, sizeof(w->cond), "%s", val);
        else if(!strcmp(line, "ICON")) snprintf(w->icon, sizeof(w->icon), "%s", val);
        else if(!strcmp(line, "TEMP")) { w->temp = atoi(val); w->has_temp = 1; }
        else if(!strcmp(line, "HI")) w->hi = atoi(val);
        else if(!strcmp(line, "LO")) w->lo = atoi(val);
        else if(!strcmp(line, "HOUR") && w->nh < 5) {
            char *p1 = strchr(val, '|');
            if(!p1) continue;
            char *p2 = strchr(p1 + 1, '|');
            if(!p2) continue;
            *p1 = 0; *p2 = 0;
            snprintf(w->ht_time[w->nh], sizeof(w->ht_time[0]), "%s", val);
            snprintf(w->ht_icon[w->nh], sizeof(w->ht_icon[0]), "%s", p1 + 1);
            weather_icon_sanitize(w->ht_icon[w->nh]);
            w->ht_temp[w->nh] = atoi(p2 + 1);
            w->nh++;
        }
    }
    fclose(f);
    weather_icon_sanitize(w->icon);
    if(!w->city[0])
        snprintf(w->city, sizeof(w->city), "Thời tiết");
}

static void wid_card(vqe_node_t *root, int x, int y, int w, int h,
                     unsigned rgb_dark, const shell_pal_t *P)
{
    vqe_color_t col = shell_theme_dark ? C(rgb_dark) : P->card;
    vq_fill(root, x, y, w, h, col, shell_theme_dark ? 242 : 248, SDP(22));
}

static void wid_tap(vqe_node_t *root, int x, int y, int w, int h, int action)
{
    vqe_node_t *hit = vq_nd(root);
    vq_box(hit, x, y, w, h);
    hit->style.radius = SDP(22);
    vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)action);
}

static void wid_caption(vqe_node_t *root, const char *text, int x, int y, int w)
{
    const shell_pal_t *P = pal();
    vqe_font_t *f = shell_font(SDP(10));
    int tw = f ? vqe_font_width(f, text, w) : SDP(40);
    int pw = tw + SDP(20), ph = SDP(20);
    int px = x + (w - pw) / 2;
    /* Frosted pill behind the caption so it stays readable on bright
     * wallpapers (the reference captions sit on the photo). */
    vq_fill(root, px, y - SDP(2), pw, ph,
            shell_theme_dark ? C(0x000000) : C(0xFFFFFF),
            shell_theme_dark ? 110 : 140, ph / 2);
    vqe_node_t *l = vq_lab(root, text, SDP(10),
                           shell_theme_dark ? C(0xFFFFFF) : P->ink2,
                           VQE_TEXT_CENTER);
    vq_text_in(l, px, y - SDP(2), pw, ph, VQE_TEXT_CENTER);
}

static void draw_weather_widget(vqe_node_t *root, int x, int y, int w, int h)
{
    const shell_pal_t *P = pal();
    weather_t wt;
    weather_load(&wt);
    int dark = shell_theme_dark;
    vqe_color_t ink = dark ? C(0xFFFFFF) : P->ink;
    vqe_color_t sub = dark ? C(0xB9C4D4) : P->ink2;
    int pad = SDP(14);

    wid_card(root, x, y, w, h, 0x2E3B4C, P);

    vqe_node_t *city = vq_lab(root, wt.city, SDP(14), ink, VQE_TEXT_LEFT);
    vq_text_in(city, x + pad, y + SDP(6), w - 2 * pad - SDP(26), SDP(20),
               VQE_TEXT_LEFT);
    vq_icon(root, shell_icon_cp(wt.icon), x + w - pad - SDP(22), y + SDP(6),
            SDP(20), sub);

    if(wt.has_temp) {
        char tb[16], hb[40];
        snprintf(tb, sizeof(tb), "%d°", wt.temp);
        vqe_node_t *t = vq_lab(root, tb, SDP(36), ink, VQE_TEXT_LEFT);
        vq_text_in(t, x + pad - SDP(2), y + SDP(24), w / 2, SDP(44),
                   VQE_TEXT_LEFT);
        snprintf(hb, sizeof(hb), "C:%d°  T:%d°", wt.hi, wt.lo);
        vqe_node_t *hl = vq_lab(root, hb, SDP(13), ink, VQE_TEXT_RIGHT);
        vq_text_in(hl, x + w / 2, y + SDP(44), w / 2 - pad, SDP(20),
                   VQE_TEXT_RIGHT);
    } else {
        vqe_node_t *t = vq_lab(root, wt.cond[0] ? wt.cond : "Chưa có dữ liệu",
                               SDP(15), sub, VQE_TEXT_LEFT);
        vq_text_in(t, x + pad, y + SDP(30), w - 2 * pad, SDP(22),
                   VQE_TEXT_LEFT);
        vqe_node_t *hint = vq_lab(root, "Chạm để cập nhật", SDP(11),
                                  dark ? C(0x8E9DB4) : P->ink3, VQE_TEXT_LEFT);
        vq_text_in(hint, x + pad, y + SDP(54), w - 2 * pad, SDP(16),
                   VQE_TEXT_LEFT);
    }

    if(wt.nh > 0) {
        vq_fill(root, x + pad, y + SDP(72), w - 2 * pad, 1,
                dark ? C(0xFFFFFF) : C(0x000000), 40, 0);
        int slotw = (w - 2 * pad) / wt.nh;
        for(int i = 0; i < wt.nh; i++) {
            int sx = x + pad + i * slotw;
            vqe_node_t *tm = vq_lab(root, wt.ht_time[i], SDP(11), sub,
                                    VQE_TEXT_CENTER);
            vq_text_in(tm, sx, y + SDP(75), slotw, SDP(13), VQE_TEXT_CENTER);
            vq_icon(root, shell_icon_cp(wt.ht_icon[i]),
                    sx + (slotw - SDP(15)) / 2, y + SDP(88), SDP(15), ink);
            char tb[12];
            snprintf(tb, sizeof(tb), "%d°", wt.ht_temp[i]);
            vqe_node_t *tt = vq_lab(root, tb, SDP(11), ink, VQE_TEXT_CENTER);
            vq_text_in(tt, sx, y + SDP(102), slotw, SDP(14), VQE_TEXT_CENTER);
        }
    }

    wid_tap(root, x, y, w, h, A_WEATHER_REFRESH);
}

static int days_in_month(int y, int m)
{
    static const int d[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if(m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return d[m - 1];
}

static void draw_calendar_widget(vqe_node_t *root, int x, int y, int w, int h)
{
    const shell_pal_t *P = pal();
    int dark = shell_theme_dark;
    vqe_color_t ink = dark ? C(0xFFFFFF) : P->ink;
    vqe_color_t sub = dark ? C(0xA7ADB8) : P->ink2;
    vqe_color_t red = dark ? C(0xFF6B60) : C(0xD92D20);
    int pad = SDP(14);

    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    static const char *wdcap[] = { "CHỦ NHẬT", "THỨ 2", "THỨ 3", "THỨ 4",
                                   "THỨ 5", "THỨ 6", "THỨ 7" };
    static const char *wdhead[] = { "T2", "T3", "T4", "T5", "T6", "T7", "CN" };

    wid_card(root, x, y, w, h, 0x17181C, P);
    int left_w = w * 34 / 100;

    vqe_node_t *wd = vq_lab(root, wdcap[tm.tm_wday], SDP(12), red,
                            VQE_TEXT_LEFT);
    vq_text_in(wd, x + pad, y + SDP(10), left_w, SDP(16), VQE_TEXT_LEFT);
    char db[8];
    snprintf(db, sizeof(db), "%d", tm.tm_mday);
    vqe_node_t *dnum = vq_lab(root, db, SDP(38), ink, VQE_TEXT_LEFT);
    vq_text_in(dnum, x + pad - SDP(2), y + SDP(26), left_w, SDP(44),
               VQE_TEXT_LEFT);
    vqe_node_t *ev = vq_lab(root, "Chưa có sự kiện", SDP(11), sub,
                            VQE_TEXT_LEFT);
    vq_text_in(ev, x + pad, y + SDP(80), left_w + SDP(24), SDP(16),
               VQE_TEXT_LEFT);

    int divx = x + left_w + pad;
    vq_fill(root, divx, y + SDP(12), 1, h - SDP(24),
            dark ? C(0xFFFFFF) : C(0x000000), 35, 0);

    int rx = divx + SDP(10);
    int rw = x + w - pad - rx;
    char mh[24];
    snprintf(mh, sizeof(mh), "THÁNG %d", tm.tm_mon + 1);
    vqe_node_t *mt = vq_lab(root, mh, SDP(12), red, VQE_TEXT_LEFT);
    vq_text_in(mt, rx, y + SDP(10), rw, SDP(16), VQE_TEXT_LEFT);

    int cellw = rw / 7;
    for(int i = 0; i < 7; i++) {
        vqe_node_t *hh = vq_lab(root, wdhead[i], SDP(8), sub,
                                VQE_TEXT_CENTER);
        vq_text_in(hh, rx + i * cellw, y + SDP(27), cellw, SDP(11),
                   VQE_TEXT_CENTER);
    }
    int off = (tm.tm_wday + 6) % 7;   /* Monday first */
    int dim = days_in_month(tm.tm_year + 1900, tm.tm_mon + 1);
    int gy = y + SDP(40);
    int rowh = SDP(11);
    for(int d = 1; d <= dim; d++) {
        int idx = off + d - 1;
        int cx = rx + (idx % 7) * cellw;
        int cy = gy + (idx / 7) * rowh;
        char db2[8];
        snprintf(db2, sizeof(db2), "%d", d);
        vqe_color_t col = ink;
        if(d == tm.tm_mday) {
            int r = SDP(8);
            vq_fill(root, cx + cellw / 2 - r, cy + rowh / 2 - r, 2 * r, 2 * r,
                    C(0xE8322A), 255, r);
            col = C(0xFFFFFF);
        }
        vqe_node_t *dl = vq_lab(root, db2, SDP(9), col, VQE_TEXT_CENTER);
        vq_text_in(dl, cx, cy, cellw, rowh, VQE_TEXT_CENTER);
    }

    wid_tap(root, x, y, w, h, A_CALENDAR_OPEN);
}

static void draw_clock_widget(vqe_node_t *root, int x, int y, int w, int h)
{
    const shell_pal_t *P = pal();
    int dark = shell_theme_dark;
    vqe_color_t ink = dark ? C(0xFFFFFF) : P->ink;
    vqe_color_t sub = dark ? C(0xA7ADB8) : P->ink2;
    int pad = SDP(16);

    wid_card(root, x, y, w, h, 0x17181C, P);
    char t[16], d[64];
    shell_clock_str(t, sizeof(t));
    shell_date_str(d, sizeof(d));
    vqe_node_t *tl = vq_lab(root, t, SDP(36), ink, VQE_TEXT_LEFT);
    vq_text_in(tl, x + pad, y + SDP(22), w - 2 * pad, SDP(44), VQE_TEXT_LEFT);
    vqe_node_t *dl = vq_lab(root, d, SDP(13), sub, VQE_TEXT_LEFT);
    vq_text_in(dl, x + pad, y + SDP(72), w - 2 * pad, SDP(18), VQE_TEXT_LEFT);

    wid_tap(root, x, y, w, h, A_CALENDAR_OPEN);
}

/* Cached cover-cropped preview of the active home wallpaper for the
 * wallpaper widget; refreshed when the wallpaper generation/source changes
 * (including every frame of a live wallpaper). */
static uint32_t *wid_wp_buf;
static int wid_wp_pw, wid_wp_ph;
static const uint32_t *wid_wp_src;
static unsigned wid_wp_gen;
static int wid_wp_dark;

static const uint32_t *wall_widget_preview(int pw, int ph)
{
    int sw = 0, sh = 0;
    const uint32_t *src = shell_wallpaper(&sw, &sh);
    if(!src || sw <= 0 || sh <= 0 || pw <= 0 || ph <= 0)
        return NULL;
    unsigned gen = shell_wallpaper_generation();
    if(wid_wp_buf && wid_wp_pw == pw && wid_wp_ph == ph &&
       wid_wp_src == src && wid_wp_gen == gen &&
       wid_wp_dark == shell_theme_dark)
        return wid_wp_buf;
    if(!wid_wp_buf || wid_wp_pw != pw || wid_wp_ph != ph) {
        free(wid_wp_buf);
        wid_wp_buf = (uint32_t *)malloc((size_t)pw * (size_t)ph * 4);
        if(!wid_wp_buf) {
            wid_wp_pw = wid_wp_ph = 0;
            return NULL;
        }
        wid_wp_pw = pw;
        wid_wp_ph = ph;
    }
    int cw = sw, ch = sh;
    long sa = (long)sw * ph, ta = (long)pw * sh;
    if(sa > ta) cw = (int)((long)sh * pw / ph);
    else ch = (int)((long)sw * ph / pw);
    if(cw < 1) cw = 1;
    if(ch < 1) ch = 1;
    int cx = (sw - cw) / 2, cy = (sh - ch) / 2;
    int r = ph * 19 / 100;
    if(r < 1) r = 1;
    for(int y = 0; y < ph; y++) {
        const uint32_t *srow = src + (size_t)(cy + (long)y * ch / ph) * (size_t)sw;
        uint32_t *drow = wid_wp_buf + (size_t)y * (size_t)pw;
        for(int x = 0; x < pw; x++) {
            uint32_t v = srow[cx + (long)x * cw / pw];
            int rr = (int)((v >> 16) & 255) * 88 / 255;
            int gg = (int)((v >> 8) & 255) * 88 / 255;
            int bb = (int)(v & 255) * 88 / 255;
            int a = 236;
            int dx = 0, dy = 0;
            if(x < r) dx = r - x;
            else if(x >= pw - r) dx = x - (pw - r - 1);
            if(y < r) dy = r - y;
            else if(y >= ph - r) dy = y - (ph - r - 1);
            if(dx > 0 && dy > 0 && dx * dx + dy * dy >= r * r)
                a = 0;
            drow[x] = ((uint32_t)a << 24) | ((uint32_t)rr << 16) |
                      ((uint32_t)gg << 8) | (uint32_t)bb;
        }
    }
    wid_wp_src = src;
    wid_wp_gen = gen;
    wid_wp_dark = shell_theme_dark;
    return wid_wp_buf;
}

static void wall_widget_info(char *mode, size_t mn, char *src, size_t sn)
{
    mode[0] = 0;
    src[0] = 0;
    char md[16] = "", kind[16] = "";
    FILE *f = fopen("/opt/state/wallpaper_home.info", "r");
    if(f) {
        char line[800];
        while(fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = 0;
            if(!strncmp(line, "mode=", 5))
                snprintf(md, sizeof(md), "%s", line + 5);
            else if(!strncmp(line, "kind=", 5))
                snprintf(kind, sizeof(kind), "%s", line + 5);
            else if(!strncmp(line, "source=", 7) && sn > 1)
                snprintf(src, sn, "%s", line + 7);
        }
        fclose(f);
    }
    if(!strcmp(md, "live"))
        snprintf(mode, mn, !strcmp(kind, "video") ? "Video động" : "Ảnh động");
    else if(!strcmp(md, "static"))
        snprintf(mode, mn, !strcmp(kind, "video") ? "Video tĩnh" : "Ảnh tĩnh");
    else if(access("/opt/state/wallpaper_live.pack", R_OK) == 0)
        snprintf(mode, mn, "Hình nền động");
    else if(access("/opt/state/wallpaper.jpg", R_OK) == 0)
        snprintf(mode, mn, "Ảnh tĩnh");
    else
        snprintf(mode, mn, "Mặc định");
    if(src[0]) {
        const char *base = strrchr(src, '/');
        if(base && base[1])
            memmove(src, base + 1, strlen(base + 1) + 1);
    }
}

static void draw_wallpaper_widget(vqe_node_t *root, int x, int y, int w, int h)
{
    const shell_pal_t *P = pal();
    int pad = SDP(16);
    wid_card(root, x, y, w, h, 0x1B2433, P);

    int pw = 320, ph = w > 0 ? pw * h / w : 100;
    if(ph < 32) ph = 32;
    const uint32_t *pv = wall_widget_preview(pw, ph);
    if(pv) {
        vqe_node_t *img = vqe_image_rgba(root, pv, pw, ph, 1);
        if(img)
            vq_box(img, x, y, w, h);
    }

    char mode[32] = "", src[256] = "";
    wall_widget_info(mode, sizeof(mode), src, sizeof(src));
    vqe_color_t ink = C(0xFFFFFF);
    vqe_color_t sub = C(0xD6DEEA);

    vq_icon(root, shell_icon_cp("wallpaper"), x + pad, y + pad - SDP(1),
            SDP(20), ink);
    vqe_node_t *t = vq_lab(root, "Hình nền", SDP(15), ink, VQE_TEXT_LEFT);
    vq_text_in(t, x + pad + SDP(28), y + pad - SDP(3), w / 2, SDP(22),
               VQE_TEXT_LEFT);

    vqe_font_t *pf = shell_font(SDP(11));
    int tw = pf ? vqe_font_width(pf, mode, 0) : SDP(64);
    int pillw = tw + SDP(22), pillh = SDP(24);
    vq_fill(root, x + w - pad - pillw, y + pad - SDP(2), pillw, pillh,
            C(0x000000), 110, pillh / 2);
    vqe_node_t *st = vq_lab(root, mode, SDP(11), ink, VQE_TEXT_CENTER);
    vq_text_in(st, x + w - pad - pillw, y + pad - SDP(2), pillw, pillh,
               VQE_TEXT_CENTER);

    char disp[64];
    vq_short_label(src[0] ? src : "Ảnh nền hệ thống", disp, sizeof(disp), 26);
    vqe_node_t *nm = vq_lab(root, disp, SDP(22), ink, VQE_TEXT_LEFT);
    vq_text_in(nm, x + pad, y + SDP(46), w - 2 * pad, SDP(30), VQE_TEXT_LEFT);

    vqe_node_t *hint = vq_lab(
        root, "Chạm để sửa · đồng bộ với ứng dụng Hình nền", SDP(11), sub,
        VQE_TEXT_LEFT);
    vq_text_in(hint, x + pad, y + h - pad - SDP(14), w - 2 * pad, SDP(16),
               VQE_TEXT_LEFT);

    wid_tap(root, x, y, w, h, A_WALLPAPER_EDIT);
}

static void draw_folder_widget(vqe_node_t *root, int x, int y, int w, int h,
                               int fi)
{
    const shell_pal_t *P = pal();
    int dark = shell_theme_dark;
    vqe_color_t ink = dark ? C(0xFFFFFF) : P->ink;
    vqe_color_t sub = dark ? C(0xA7ADB8) : P->ink2;
    int pad = SDP(14);

    wid_card(root, x, y, w, h, 0x17181C, P);
    if(fi < 0) {
        vqe_node_t *t = vq_lab(root, "Chưa có thùng chứa", SDP(15), ink,
                               VQE_TEXT_CENTER);
        vq_text_in(t, x + pad, y + SDP(36), w - 2 * pad, SDP(22),
                   VQE_TEXT_CENTER);
        vqe_node_t *s = vq_lab(root, "Nhấn giữ một biểu tượng để tạo thùng chứa",
                               SDP(11), sub, VQE_TEXT_CENTER);
        vq_text_in(s, x + pad, y + SDP(62), w - 2 * pad, SDP(16),
                   VQE_TEXT_CENTER);
        wid_tap(root, x, y, w, h, A_FOLDER_WIDGET);
        return;
    }

    vqe_node_t *t = vq_lab(root, vq_folder_name(fi), SDP(14), ink,
                           VQE_TEXT_LEFT);
    vq_text_in(t, x + pad, y + SDP(8), w - 2 * pad - SDP(90), SDP(20),
               VQE_TEXT_LEFT);
    const char *ids[32];
    int nall = vq_folder_apps(fi, ids, 32);
    char cnt[32];
    snprintf(cnt, sizeof(cnt), "%d ứng dụng", nall);
    vqe_node_t *c = vq_lab(root, cnt, SDP(11), sub, VQE_TEXT_RIGHT);
    vq_text_in(c, x + w - pad - SDP(90), y + SDP(8), SDP(90), SDP(20),
               VQE_TEXT_RIGHT);

    int cols = 4;
    int plate = SDP(34);
    int pitch = (w - 2 * pad) / cols;
    for(int k = 0; k < nall && k < 8; k++) {
        int ai = app_find(ids[k]);
        if(ai < 0) continue;
        int ix = x + pad + (k % cols) * pitch + (pitch - plate) / 2;
        int iy = y + SDP(34) + (k / cols) * SDP(46);
        if(vq_app_has_icon(ai))
            vq_app_icon(root, ai, ix, iy, plate, C(0xFFFFFF));
        else {
            vq_app_plate(root, ai, ix, iy, plate);
            vq_app_icon(root, ai, ix + SDP(5), iy + SDP(5), plate - SDP(10),
                        P->ink);
        }
    }
    wid_tap(root, x, y, w, h, A_FOLDERW_BASE + fi);
}

/* ---------- launcher boot connectivity notification ----------
 * Shown once on Home after boot (until closed): SIM/mobile, Wi-Fi and
 * Bluetooth state from the real sysfs/QRTR/interface state, updated live
 * while the card is visible (e.g. Wi-Fi moving to "Đã kết nối" after WLFW).
 */
static int conn_notif_closed;
static int64_t conn_notif_probe_ms;
static char conn_sim[96] = "", conn_wifi[96] = "", conn_bt[96] = "";
static int conn_sim_k = 2, conn_wifi_k = 2, conn_bt_k = 2;
static char conn_ssid[48];
static int64_t conn_ssid_ms;

static int conn_probe_now(int force)
{
    int64_t now = home_now_ms();
    if(!force && conn_notif_probe_ms && now - conn_notif_probe_ms < 1000)
        return 0;
    conn_notif_probe_ms = now;
    char ns[96], nw[96], nb[96];
    int ks, kw, kb;

    if(access("/dev/subsys_modem", F_OK) != 0) {
        ks = 3;
        snprintf(ns, sizeof(ns), "Chưa nạp modem");
    } else {
        int uim = 0;
        FILE *f = fopen("/tmp/qrtr-ns.log", "r");
        if(f) {
            char line[160];
            while(fgets(line, sizeof(line), f)) {
                if(strstr(line, "server svc=11 ") || strstr(line, "svc=11 inst=")) {
                    uim = 1;
                    break;
                }
            }
            fclose(f);
        }
        ks = 2;
        if(uim)
            snprintf(ns, sizeof(ns), "Modem + UIM OK · chưa có QMI");
        else
            snprintf(ns, sizeof(ns), "Modem PIL OK · chưa có QMI");
    }

    char st[24] = "";
    if(access("/sys/class/net/wlan0", F_OK) != 0) {
        conn_ssid[0] = 0;
        if(access("/dev/wlan", F_OK) == 0 ||
           access("/sys/module/wlan", F_OK) == 0) {
            kw = 2;
            snprintf(nw, sizeof(nw), "Đang khởi động (WLFW/BDF)");
        } else {
            kw = 3;
            snprintf(nw, sizeof(nw), "Không có thiết bị Wi-Fi");
        }
    } else {
        nv_read_str("/sys/class/net/wlan0/operstate", st, sizeof(st));
        if(strncmp(st, "up", 2) != 0) {
            conn_ssid[0] = 0;
            kw = 2;
            snprintf(nw, sizeof(nw), "Đang kết nối...");
        } else {
            if(!conn_ssid[0] || now - conn_ssid_ms > 2000) {
                conn_ssid_ms = now;
                char ssid[48] = "";
                FILE *p = popen("/sbin/wpa_cli -i wlan0 status 2>/dev/null", "r");
                if(p) {
                    char line[160];
                    while(fgets(line, sizeof(line), p)) {
                        if(!strncmp(line, "ssid=", 5)) {
                            char *v = line + 5;
                            v[strcspn(v, "\r\n")] = 0;
                            snprintf(ssid, sizeof(ssid), "%s", v);
                            break;
                        }
                    }
                    pclose(p);
                }
                if(ssid[0])
                    snprintf(conn_ssid, sizeof(conn_ssid), "%s", ssid);
            }
            if(conn_ssid[0]) {
                kw = 1;
                snprintf(nw, sizeof(nw), "Đã kết nối: %s", conn_ssid);
            } else {
                kw = 2;
                snprintf(nw, sizeof(nw), "Đã lên wlan0 · đang lấy địa chỉ");
            }
        }
    }

    if(access("/sys/class/bluetooth/hci0", F_OK) != 0) {
        kb = 3;
        snprintf(nb, sizeof(nb), "Không có bộ điều khiển");
    } else {
        char addr[32] = "";
        nv_read_str("/sys/class/bluetooth/hci0/address", addr, sizeof(addr));
        if(!addr[0]) {
            kb = 2;
            snprintf(nb, sizeof(nb), "hci0 chưa bind bộ điều khiển");
        } else if(shell_bt_on()) {
            kb = 1;
            snprintf(nb, sizeof(nb), "Đã bật · %.17s", addr);
        } else {
            kb = 0;
            snprintf(nb, sizeof(nb), "Đang tắt");
        }
    }

    int changed = strcmp(ns, conn_sim) || strcmp(nw, conn_wifi) ||
                  strcmp(nb, conn_bt) || ks != conn_sim_k ||
                  kw != conn_wifi_k || kb != conn_bt_k;
    if(changed) {
        snprintf(conn_sim, sizeof(conn_sim), "%s", ns);
        snprintf(conn_wifi, sizeof(conn_wifi), "%s", nw);
        snprintf(conn_bt, sizeof(conn_bt), "%s", nb);
        conn_sim_k = ks;
        conn_wifi_k = kw;
        conn_bt_k = kb;
    }
    return changed;
}

int vq_conn_notif_poll(void)
{
    if(conn_notif_closed || shell_screen != S_HOME)
        return 0;
    return conn_probe_now(0);
}

static void conn_notif_noop(vqe_node_t *n, void *u) { (void)n; (void)u; }

static void conn_notif_close_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    conn_notif_closed = 1;
    shell_dirty = 1;
}

static uint32_t conn_kind_color(int k)
{
    switch(k) {
    case 1: return 0x34C759u;   /* OK / connected */
    case 2: return 0xFFB020u;   /* starting / limited */
    case 3: return 0xFF5A52u;   /* missing / failed */
    default: return 0x8E8E93u;  /* off */
    }
}

static void conn_notif_row(vqe_node_t *root, int x, int y, int w, int rh,
                           const char *label, const char *value, int kind,
                           int last, uint32_t ink, uint32_t mut, uint32_t line)
{
    int d = SDP(8);
    vq_fill(root, x + SDP(18) - d / 2, y + rh / 2 - d / 2, d, d,
            C(conn_kind_color(kind)), 255, d / 2);
    vqe_node_t *l = vq_lab(root, label, SDP(11), C(mut), VQE_TEXT_LEFT);
    if(l) vq_text_in(l, x + SDP(32), y, SDP(84), rh, VQE_TEXT_LEFT);
    char buf[96];
    vq_short_label(value, buf, sizeof(buf), 32);
    vqe_node_t *v = vq_lab(root, buf, SDP(11), C(ink), VQE_TEXT_LEFT);
    if(v) vq_text_in(v, x + SDP(120), y, w - SDP(134), rh, VQE_TEXT_LEFT);
    if(!last)
        vq_fill(root, x + SDP(32), y + rh - 1, w - SDP(48), 1, C(line), 55, 0);
}

static void conn_notif_draw(vqe_node_t *root)
{
    if(conn_notif_closed)
        return;
    conn_probe_now(1);
    int dark = shell_theme_dark;
    uint32_t ink = dark ? 0xF4F6FAu : 0x15171Cu;
    uint32_t mut = dark ? 0xA9B3C3u : 0x6B7280u;
    uint32_t line = dark ? 0x3A4150u : 0xE2E6ECu;
    uint32_t card_col = dark ? 0x1B1D23u : 0xFFFFFFu;
    int x = SDP(12), w = SW() - 2 * x;
    int top = nv_status_height() + SDP(8);
    int rh = SDP(32);
    int h = SDP(56) + 3 * rh + SDP(8);
    vqe_node_t *card = vq_fill(root, x, top, w, h, C(card_col), 246, SDP(22));
    if(card) {
        card->style.border = C(dark ? 0x3A3F4Bu : 0xE0E4EBu);
        card->style.border_opa = 220;
        card->style.border_w = 2;
        card->style.shadow_opa = 70;
        card->style.shadow_w = SDP(12);
        card->style.shadow_dy = SDP(4);
        vqe_node_set_tap(card, conn_notif_noop, NULL);
    }
    int isz = SDP(36);
    int ix = x + SDP(12), iy = top + SDP(10);
    vq_fill(root, ix, iy, isz, isz, C(0x2E9B4Bu), 255, isz / 2);
    vq_icon(root, shell_icon_cp("phone"), ix + (isz - SDP(18)) / 2,
            iy + (isz - SDP(18)) / 2, SDP(18), C(0xFFFFFFu));
    vqe_node_t *t = vq_lab(root, "Kết nối di động", SDP(14), C(ink),
                           VQE_TEXT_LEFT);
    if(t) vq_text_in(t, x + SDP(58), top + SDP(9), w - SDP(110),
                     SDP(24), VQE_TEXT_LEFT);
    vqe_node_t *sub = vq_lab(root, "Trạng thái SIM, Wi-Fi, Bluetooth",
                             SDP(10), C(mut), VQE_TEXT_LEFT);
    if(sub) vq_text_in(sub, x + SDP(58), top + SDP(30), w - SDP(110),
                       SDP(18), VQE_TEXT_LEFT);
    {
        int cb = SDP(34);
        vqe_node_t *hit = vq_nd(root);
        vq_box(hit, x + w - SDP(42), top + SDP(7), cb, cb);
        vqe_node_set_tap(hit, conn_notif_close_tap, NULL);
        vq_icon(root, 0xE5CD, x + w - SDP(42) + (cb - SDP(16)) / 2,
                top + SDP(7) + (cb - SDP(16)) / 2, SDP(16), C(mut));
    }
    int ry = top + SDP(54);
    conn_notif_row(root, x, ry, w, rh, "Di động", conn_sim, conn_sim_k, 0,
                   ink, mut, line);
    conn_notif_row(root, x, ry + rh, w, rh, "Wi-Fi", conn_wifi, conn_wifi_k, 0,
                   ink, mut, line);
    conn_notif_row(root, x, ry + 2 * rh, w, rh, "Bluetooth", conn_bt,
                   conn_bt_k, 1, ink, mut, line);
}

vqe_node_t *vq_build_home(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    home_items_build();
    home_grid_t g;
    home_grid(&g);
    if(home_page >= g.pages) home_page = g.pages - 1;
    if(home_page < 0) home_page = 0;

    const uint32_t *bgpx = home_bg_image();
    if(bgpx) {
        vqe_node_t *img = vqe_image_opaque(root, bgpx, SW(), SH());
        if(img) vq_box(img, 0, 0, SW(), SH());
    } else {
        wall(root);
    }
    vq_status_bar(root, !shell_theme_dark);

    int fy = hpage_first(&g, home_page);
    int jiggle = home_edit_mode && home_drag_ai < 0;
    for(int idx = 0; idx < home_nitems; idx++) {
        if(item_page[idx] != home_page) continue;
        int hx = g.margin + item_col[idx] * (g.icon + g.gap);
        int hy = fy + item_row[idx] * g.pitch;
        int jx = 0, jy = 0;
        if(jiggle) home_jiggle_offset(idx, &jx, &jy);
        if(idx < folder_base)
            home_cell(root, item_ai[idx], hx + jx, hy + jy, g.icon);
        else
            folder_cell(root, idx - folder_base, hx + jx, hy + jy, g.icon);
    }

    if(napps == 0) {
        vqe_node_t *empty = vq_lab(root, "Chưa có ứng dụng nào trong /opt/apps",
                                   vq_hw(15), P->ink2, VQE_TEXT_CENTER);
        vq_text_in(empty, 0, g.first, SW(), vq_hw(24), VQE_TEXT_CENTER);
    }

    /* Medium widgets across the top of the first page only. */
    if(home_page == 0 && g.wid_count) {
        int wx = g.margin, ww = SW() - 2 * g.margin, wy = g.first;
        int whh = SDP(WID_H_DP);
        if(g.wid_weather) {
            draw_weather_widget(root, wx, wy, ww, whh);
            wid_caption(root, "Thời tiết", wx, wy + whh + SDP(2), ww);
            wy += SDP(WID_H_DP + WID_CAP_DP);
        }
        if(g.wid_calendar) {
            draw_calendar_widget(root, wx, wy, ww, whh);
            wid_caption(root, "Lịch", wx, wy + whh + SDP(2), ww);
            wy += SDP(WID_H_DP + WID_CAP_DP);
        }
        if(g.wid_clock) {
            draw_clock_widget(root, wx, wy, ww, whh);
            wid_caption(root, "Đồng hồ", wx, wy + whh + SDP(2), ww);
            wy += SDP(WID_H_DP + WID_CAP_DP);
        }
        if(g.wid_wallpaper) {
            draw_wallpaper_widget(root, wx, wy, ww, whh);
            wid_caption(root, "Hình nền", wx, wy + whh + SDP(2), ww);
            wy += SDP(WID_H_DP + WID_CAP_DP);
        }
        if(g.wid_folder_on) {
            if(g.wid_folder_n == 0) {
                draw_folder_widget(root, wx, wy, ww, whh, -1);
                wid_caption(root, "Thùng chứa", wx, wy + whh + SDP(2), ww);
            } else {
                for(int j = 0; j < g.wid_folder_n; j++) {
                    int fi = wid_drag_pos >= 0 ? wid_drag_order[j]
                                                 : g.wid_folders[j];
                    int yy = wy;
                    if(wid_drag_pos == j)
                        yy = wid_drag_y - wid_drag_off;
                    draw_folder_widget(root, wx, yy, ww, whh, fi);
                    char cap[64];
                    vq_short_label(vq_folder_name(fi), cap, sizeof(cap), 12);
                    wid_caption(root, cap, wx, yy + whh + SDP(2), ww);
                    wy += SDP(WID_H_DP + WID_CAP_DP);
                }
            }
        }
    }

    /* Search pill above the dock; the page dots live inside it. */
    int dot = vq_hw(7);
    int ndots = g.pages < 6 ? g.pages : 6;
    int dots_w = ndots > 1 ? ndots * dot + (ndots - 1) * dot : 0;
    int pill_h = vq_hh(40);
    int pill_w = vq_hw(14) + vq_hw(15) + vq_hw(9) + vq_hw(58) + vq_hw(14);
    if(dots_w) pill_w += vq_hw(12) + dots_w;
    int pill_x = SW() / 2 - pill_w / 2;
    int pill_y = g.dock_top - vq_hh(26) - pill_h;
    vq_fill(root, pill_x, pill_y, pill_w, pill_h, P->card, 170, pill_h / 2);
    vq_icon(root, shell_icon_cp("search"), pill_x + vq_hw(14),
            pill_y + (pill_h - vq_hw(15)) / 2, vq_hw(15), P->ink2);
    vqe_node_t *pt = vq_lab(root, "Tìm kiếm", SDP(12), P->ink2, VQE_TEXT_LEFT);
    vq_text_in(pt, pill_x + vq_hw(38), pill_y, vq_hw(58), pill_h, VQE_TEXT_LEFT);
    int dot_x = pill_x + pill_w - vq_hw(14) - dots_w;
    for(int p = 0; p < ndots; p++)
        vq_fill(root, dot_x + p * dot * 2, pill_y + (pill_h - dot) / 2, dot, dot,
                p == home_page ? P->ink : P->ink3,
                p == home_page ? 240 : 110, dot / 2);
    {
        vqe_node_t *ph = vq_nd(root);
        vq_box(ph, pill_x, pill_y, pill_w, pill_h);
        vqe_node_set_tap(ph, vq_action, (void *)(intptr_t)A_APPS_OPEN);
    }

    /* Frosted dock panel behind the dock icons. */
    vq_fill(root, SDP(14), g.dock_top, SW() - 2 * SDP(14), g.dock_h,
            shell_theme_dark ? C(0x14181E) : C(0xFFFFFF),
            shell_theme_dark ? 150 : 130, SDP(26));

    int dm = vq_hw(8);
    const int *dock_draw = home_drag_ai >= 0 ? home_drag_dock_preview
                                             : dock_idx;
    for(int s = 0; s < 4; s++) {
        int ai = dock_draw[s];
        int cx = dm + (SW() - 2 * dm) * (2 * s + 1) / 8;
        int cy = g.dock_top + (g.dock_h - g.icon) / 2;
        if(ai == HOME_DOCK_PLACEHOLDER) {
            int rad = g.icon * 22 / 100;
            vqe_node_t *ring = vq_fill(root, cx - g.icon / 2, cy,
                                       g.icon, g.icon, P->accent, 30, rad);
            if(ring) {
                ring->style.border_w = SDP(2);
                if(ring->style.border_w < 2) ring->style.border_w = 2;
                ring->style.border = P->accent;
                ring->style.border_opa = 235;
            }
            continue;
        }
        if(ai < 0 || ai >= napps) continue;
        if(vq_home_app_hidden(apps[ai].id)) continue;
        int dgsz = (apps[ai].icon_tile || vq_app_has_icon(ai)) ? g.icon : g.icon * 58 / 100;
        if(!vq_app_has_icon(ai) && !apps[ai].icon_tile)
            vq_app_plate(root, ai, cx - g.icon / 2, cy, g.icon);
        vq_app_icon(root, ai, cx - dgsz / 2, cy + (g.icon - dgsz) / 2, dgsz,
                    C(0xFFFFFF));
        vq_app_badge_draw(root, ai, cx - g.icon / 2, cy, g.icon);
        vqe_node_t *cell = vq_nd(root);
        vq_box(cell, cx - g.icon / 2, cy, g.icon, g.icon);
        vqe_node_set_tap(cell, vq_app_tap, (void *)(intptr_t)ai);
    }

    int bar_w = vq_hw(134), bar_h = vq_hh(5);
    if(bar_h < 3) bar_h = 3;
    vq_fill(root, SW() / 2 - bar_w / 2, SH() - vq_hh(8) - bar_h,
            bar_w, bar_h, P->ink, 200, bar_h / 2);

    /* Slot preview or folder-merge highlight for the dragged icon. */
    if(home_drag_ai >= 0 && home_drag_target_valid &&
       home_drag_target_page == home_page) {
        int sx = g.margin + home_drag_target_col * (g.icon + g.gap);
        int sy = fy + home_drag_target_row * g.pitch;
        int rad = g.icon * 22 / 100;
        vqe_node_t *ring = vq_fill(root, sx, sy, g.icon, g.icon, P->accent,
                                   home_drag_merge_ready ? 44 : 28, rad);
        if(ring) {
            ring->style.border_w = SDP(2);
            if(ring->style.border_w < 2) ring->style.border_w = 2;
            ring->style.border = P->accent;
            ring->style.border_opa = 235;
        }
        if(home_drag_merge_ready) {
            int cw = SDP(140), ch = SDP(28);
            int cx = sx + g.icon / 2 - cw / 2;
            if(cx < g.margin) cx = g.margin;
            if(cx + cw > SW() - g.margin) cx = SW() - g.margin - cw;
            int cy = sy - ch - SDP(6);
            if(cy < g.first) cy = sy + g.icon + SDP(4);
            vq_fill(root, cx, cy, cw, ch, P->card, 235, ch / 2);
            vqe_node_t *hl = vq_lab(root, "Gộp vào thư mục", SDP(12),
                                    P->ink, VQE_TEXT_CENTER);
            if(hl) vq_text_in(hl, cx, cy, cw, ch, VQE_TEXT_CENTER);
        }
    }

    /* Edit / jiggle mode Done pill. */
    if(home_edit_mode) {
        int pw = SDP(78), ph = SDP(34);
        int px = SW() - g.margin - pw;
        int py = nv_status_height() + SDP(6);
        vq_fill(root, px, py, pw, ph, P->accent, 235, ph / 2);
        vqe_node_t *dl = vq_lab(root, "Xong", SDP(14), P->on_accent,
                                VQE_TEXT_CENTER);
        if(dl) vq_text_in(dl, px, py, pw, ph, VQE_TEXT_CENTER);
    }

    /* Spring-loaded edge scroll indicator. */
    if(home_drag_ai >= 0 && drag_edge_dir != 0) {
        int bw = SDP(4);
        if(bw < 2) bw = 2;
        int bh = SDP(130);
        int by = home_drag_y - bh / 2;
        if(by < g.first) by = g.first;
        if(by + bh > g.dock_top) by = g.dock_top - bh;
        if(by < 0) by = 0;
        int bx = drag_edge_dir > 0 ? SW() - bw - SDP(2) : SDP(2);
        vq_fill(root, bx, by, bw, bh, P->accent, 190, bw / 2);
    }

    /* Lifted drag layer: enlarged icon with a soft shadow above the grid. */
    if(home_drag_ai >= 0 && home_drag_ai < napps) {
        int sz = g.icon * 118 / 100;
        int fcx = home_drag_x, fcy = home_drag_y;
        int mm = SDP(4);
        if(fcx < sz / 2 + mm) fcx = sz / 2 + mm;
        if(fcx > SW() - sz / 2 - mm) fcx = SW() - sz / 2 - mm;
        int top_lim = nv_status_height() + sz / 2;
        if(fcy < top_lim) fcy = top_lim;
        if(fcy > SH() - sz / 2 - SDP(6)) fcy = SH() - sz / 2 - SDP(6);
        int cx = fcx - sz / 2, cy = fcy - sz / 2;
        int rad = sz * 22 / 100;
        vq_fill(root, cx + SDP(2), cy + SDP(12), sz, sz, C(0x000000), 28, rad);
        vq_fill(root, cx, cy + SDP(8), sz, sz, C(0x000000), 55, rad);
        vq_fill(root, cx + SDP(1), cy + SDP(3), sz, sz, C(0x000000), 32, rad);
        vq_app_plate(root, home_drag_ai, cx, cy, sz);
        int gsz = (apps[home_drag_ai].icon_tile ||
                   vq_app_has_icon(home_drag_ai)) ? sz : sz * 58 / 100;
        vq_app_icon(root, home_drag_ai, cx + (sz - gsz) / 2,
                    cy + (sz - gsz) / 2, gsz, C(0xFFFFFF));
    }

    conn_notif_draw(root);
    vq_toast(root);
    return root;
}

/* ---------- app drawer ---------- */
vqe_node_t *vq_build_apps(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    wall(root);
    vq_status_bar(root, !shell_theme_dark);

    vqe_node_t *title = vq_lab(root, "Ứng dụng", vq_hw(22), P->ink,
                               VQE_TEXT_LEFT);
    vq_text_in(title, vq_hw(20), vq_hh(44), SW() - vq_hw(40), vq_hh(30),
               VQE_TEXT_LEFT);

    int plate = vq_hw(60);
    int gap = vq_hw(32);
    int cols = (SW() - vq_hw(32)) / (plate + gap);
    if(cols < 4) cols = 4;
    if(cols > 8) cols = 8;
    int margin = (SW() - cols * plate - (cols - 1) * gap) / 2;
    if(margin < vq_hw(12)) margin = vq_hw(12);
    int row_h = vq_hh(107);
    int y0 = vq_hh(115);
    int rows = (napps + cols - 1) / cols;
    if(rows < 1) rows = 1;

    vqe_node_t *view = vq_nd(root);
    vq_box(view, 0, y0, SW(), SH() - y0 - vq_hh(28));
    view->flags |= VQE_FLAG_SCROLL;
    vqe_node_set_flow(view, VQE_FLOW_COLUMN, VQE_ALIGN_START,
                      VQE_ALIGN_START, 0);
    vqe_node_set_pad(view, 0);
    view->style.bg_opa = 0;
    apps_view = view;

    for(int r = 0; r < rows; r++) {
        vqe_node_t *row = vq_nd(view);
        vqe_node_set_size(row, SW(), row_h);
        for(int c = 0; c < cols; c++) {
            int i = r * cols + c;
            if(i >= napps) break;
            int cx = margin + c * (plate + gap);
            vq_app_cell(row, i, cx, vq_hh(12), plate, 4, 1);
        }
    }

    if(!napps) {
        vqe_node_t *empty = vq_lab(root, "Chưa có ứng dụng nào", vq_hw(15),
                                   P->ink2, VQE_TEXT_CENTER);
        vq_text_in(empty, 0, SH() / 2, SW(), vq_hh(20), VQE_TEXT_CENTER);
    }

    int gbar_w = vq_hw(134), gbar_h = vq_hh(5);
    if(gbar_h < 3) gbar_h = 3;
    vq_fill(root, SW() / 2 - gbar_w / 2, SH() - vq_hh(8) - gbar_h,
            gbar_w, gbar_h, P->ink, 110, gbar_h / 2);

    vq_toast(root);
    return root;
}

/* ---------- recents ---------- */
vqe_node_t *vq_build_recents_old(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    wall_dim(root, 170);

    vqe_node_t *title = vq_lab(root, "Gần đây", SDP(24), P->ink,
                               VQE_TEXT_LEFT);
    vq_text_in(title, SDP(24), SDP(40), SW() / 2, SDP(36), VQE_TEXT_LEFT);

    /* Optional memory readout: free RAM from /proc/meminfo. */
    if(nv_read_int("/opt/state/recents_mem", 0)) {
        long total = 0, avail = 0;
        FILE *mf = fopen("/proc/meminfo", "r");
        char line[128];
        while(mf && fgets(line, sizeof(line), mf)) {
            if(!strncmp(line, "MemTotal:", 9))
                total = atol(line + 9);
            else if(!strncmp(line, "MemAvailable:", 13))
                avail = atol(line + 13);
        }
        if(mf)
            fclose(mf);
        if(total > 0) {
            char mem[80];
            snprintf(mem, sizeof(mem), "RAM trống %d%% · %ld MB",
                     (int)(avail * 100 / total), avail / 1024);
            vqe_node_t *ml = vq_lab(root, mem, SDP(12), P->ink3, VQE_TEXT_RIGHT);
            vq_text_in(ml, SW() / 2, SDP(76), SW() / 2 - SDP(24), SDP(22),
                       VQE_TEXT_RIGHT);
        }
    }

    if(nrecent > 0) {
        vqe_node_t *clear = vq_lab(root, "Xóa tất cả", SDP(13), P->ink2,
                                   VQE_TEXT_RIGHT);
        vq_text_in(clear, SW() / 2, SDP(40), SW() / 2 - SDP(24), SDP(36),
                   VQE_TEXT_RIGHT);
        vqe_node_set_tap(clear, vq_action, (void *)(intptr_t)A_CLEAR_RECENT);
    }

    int y = SDP(110);
    int card_h = SDP(58);
    int card_w = SW() - SDP(48);

    if(nrecent == 0 && shell_njobs == 0) {
        vqe_node_t *empty = vq_lab(root, "Chưa có ứng dụng nào được mở",
                                   SDP(15), P->ink2, VQE_TEXT_CENTER);
        vq_text_in(empty, 0, SH() / 2 - SDP(40), SW(), SDP(28),
                   VQE_TEXT_CENTER);
    }

    for(int j = 0; j < shell_njobs && y + card_h < SH() - SDP(60); j++) {
        int ai = app_find(shell_jobs[j].id);
        const char *name = ai >= 0 ? apps[ai].name : shell_jobs[j].id;
        uint32_t ic = ai >= 0 ? shell_icon_cp_for_app(name)
                              : shell_icon_cp("apps");

        vq_fill(root, SDP(24), y, card_w, card_h, P->card, 240, SDP(18));

        int plate_x = SDP(38), plate_y = y + SDP(10), plate_sz = SDP(38);
        vq_fill(root, plate_x, plate_y, plate_sz, plate_sz,
                C(vq_tint(name)), 230, SDP(11));
        int isz = plate_sz * 5 / 8;
        if(ai >= 0)
            vq_app_icon(root, ai, plate_x + (plate_sz - isz) / 2,
                        plate_y + (plate_sz - isz) / 2, isz, C(0xFFFFFF));
        else
            vq_icon(root, ic, plate_x + (plate_sz - isz) / 2,
                    plate_y + (plate_sz - isz) / 2, isz, C(0xFFFFFF));

        vqe_node_t *nm = vq_lab(root, name, SDP(15), P->ink, VQE_TEXT_LEFT);
        vq_text_in(nm, SDP(88), y + SDP(6), card_w - SDP(180), SDP(26),
                   VQE_TEXT_LEFT);
        vqe_node_t *sub = vq_lab(root, "Đang chạy", SDP(12), P->good,
                                 VQE_TEXT_LEFT);
        vq_text_in(sub, SDP(88), y + SDP(30), card_w - SDP(180), SDP(20),
                   VQE_TEXT_LEFT);

        if(ai >= 0) {
            vqe_node_t *hit = vq_nd(root);
            vq_box(hit, SDP(24), y, card_w - SDP(64), card_h);
            hit->style.radius = SDP(18);
            vqe_node_set_tap(hit, vq_app_tap, (void *)(intptr_t)ai);
        }

        vqe_node_t *x = vq_lab(root, "×", SDP(22), P->ink2, VQE_TEXT_CENTER);
        vq_text_in(x, SW() - SDP(24) - SDP(56), y, SDP(40), card_h,
                   VQE_TEXT_CENTER);
        vqe_node_set_tap(x, vq_close_job, (void *)(intptr_t)ai);

        y += card_h + SDP(14);
    }

    for(int k = 0; k < nrecent && y + card_h < SH() - SDP(60); k++) {
        if(shell_job_find(recent_ids[k]) >= 0) continue;

        int ai = app_find(recent_ids[k]);
        const char *name = ai >= 0 ? apps[ai].name : recent_ids[k];
        uint32_t ic = ai >= 0 ? shell_icon_cp_for_app(name)
                              : shell_icon_cp("apps");

        vq_fill(root, SDP(24), y, card_w, card_h, P->card, 240, SDP(18));

        int plate_x = SDP(38), plate_y = y + SDP(10), plate_sz = SDP(38);
        vq_fill(root, plate_x, plate_y, plate_sz, plate_sz,
                C(vq_tint(name)), 230, SDP(11));
        int isz = plate_sz * 5 / 8;
        if(ai >= 0)
            vq_app_icon(root, ai, plate_x + (plate_sz - isz) / 2,
                        plate_y + (plate_sz - isz) / 2, isz, C(0xFFFFFF));
        else
            vq_icon(root, ic, plate_x + (plate_sz - isz) / 2,
                    plate_y + (plate_sz - isz) / 2, isz, C(0xFFFFFF));

        vqe_node_t *nm = vq_lab(root, name, SDP(15), P->ink, VQE_TEXT_LEFT);
        vq_text_in(nm, SDP(88), y + SDP(6), card_w - SDP(180), SDP(26),
                   VQE_TEXT_LEFT);
        vqe_node_t *sub = vq_lab(root, ai >= 0 ? apps[ai].id : recent_ids[k],
                                 SDP(12), P->ink3, VQE_TEXT_LEFT);
        vq_text_in(sub, SDP(88), y + SDP(30), card_w - SDP(180), SDP(20),
                   VQE_TEXT_LEFT);

        if(ai >= 0) {
            vqe_node_t *hit = vq_nd(root);
            vq_box(hit, SDP(24), y, card_w - SDP(64), card_h);
            hit->style.radius = SDP(18);
            vqe_node_set_tap(hit, vq_app_tap, (void *)(intptr_t)ai);
        }

        vqe_node_t *x = vq_lab(root, "×", SDP(22), P->ink2, VQE_TEXT_CENTER);
        vq_text_in(x, SW() - SDP(24) - SDP(56), y, SDP(40), card_h,
                   VQE_TEXT_CENTER);
        vqe_node_set_tap(x, vq_close_recent, (void *)(intptr_t)k);

        y += card_h + SDP(14);
    }

    vqe_node_t *hint = vq_lab(root, "Nhấn để chuyển ứng dụng · × để đóng",
                              SDP(12), P->ink3, VQE_TEXT_CENTER);
    vq_text_in(hint, 0, SH() - SDP(44), SW(), SDP(20), VQE_TEXT_CENTER);

    vq_toast(root);
    return root;
}


/* ---------- folder-widget drag reorder ---------- */


int vq_widget_dragging(void) { return wid_drag_pos >= 0; }

static int wid_folder_top(home_grid_t *g)
{
    int pre = (g->wid_weather != 0) + (g->wid_calendar != 0) +
              (g->wid_clock != 0) + (g->wid_wallpaper != 0);
    return g->first + pre * SDP(WID_H_DP + WID_CAP_DP);
}

int vq_widget_folder_slot_at(int x, int y)
{
    if(home_page != 0) return -1;
    home_grid_t g;
    home_grid(&g);
    if(!g.wid_folder_on || g.wid_folder_n <= 0) return -1;
    int wx = g.margin, ww = SW() - 2 * g.margin;
    if(x < wx || x >= wx + ww) return -1;
    int top = wid_folder_top(&g), wh = SDP(WID_H_DP);
    for(int j = 0; j < g.wid_folder_n; j++) {
        int y0 = top + j * SDP(WID_H_DP + WID_CAP_DP);
        if(y >= y0 && y < y0 + wh) return j;
    }
    return -1;
}

void vq_widget_drag_begin(int slot, int x, int y)
{
    (void)x;
    home_grid_t g;
    home_grid(&g);
    if(slot < 0 || slot >= g.wid_folder_n) return;
    wid_drag_n = g.wid_folder_n;
    for(int i = 0; i < wid_drag_n; i++)
        wid_drag_order[i] = g.wid_folders[i];
    wid_drag_pos = slot;
    wid_drag_y = y;
    wid_drag_off = y - (wid_folder_top(&g) +
                        slot * SDP(WID_H_DP + WID_CAP_DP));
    shell_vibrate(16);
    shell_dirty = 1;
}

void vq_widget_drag_move(int x, int y)
{
    (void)x;
    if(wid_drag_pos < 0) return;
    wid_drag_y = y;
    home_grid_t g;
    home_grid(&g);
    int wh = SDP(WID_H_DP), step = SDP(WID_H_DP + WID_CAP_DP);
    int top = wid_folder_top(&g);
    for(;;) {
        int center = y - wid_drag_off + wh / 2;
        if(wid_drag_pos > 0) {
            int prevc = top + (wid_drag_pos - 1) * step + wh / 2;
            if(center < prevc) {
                int t = wid_drag_order[wid_drag_pos];
                wid_drag_order[wid_drag_pos] = wid_drag_order[wid_drag_pos - 1];
                wid_drag_order[wid_drag_pos - 1] = t;
                wid_drag_pos--;
                continue;
            }
        }
        if(wid_drag_pos < wid_drag_n - 1) {
            int nextc = top + (wid_drag_pos + 1) * step + wh / 2;
            if(center > nextc) {
                int t = wid_drag_order[wid_drag_pos];
                wid_drag_order[wid_drag_pos] = wid_drag_order[wid_drag_pos + 1];
                wid_drag_order[wid_drag_pos + 1] = t;
                wid_drag_pos++;
                continue;
            }
        }
        break;
    }
    shell_dirty = 1;
}

void vq_widget_drag_end(int x, int y)
{
    (void)x; (void)y;
    if(wid_drag_pos < 0) return;
    vq_folder_widget_save_order(wid_drag_order, wid_drag_n);
    wid_drag_pos = -1;
    wid_drag_n = 0;
    shell_dirty = 1;
}

/* ---------- home edit mode, drag shadow, edge scroll & layout persist ---------- */
static int home_drag_snap_page[HOME_MAX_ITEMS];
static int home_drag_snap_row[HOME_MAX_ITEMS];
static int home_drag_snap_col[HOME_MAX_ITEMS];
static int home_drag_snap_pages = 1;
static int home_drag_orig_page = -1, home_drag_orig_row, home_drag_orig_col;
static int64_t home_drag_hover_since;
static int64_t drag_edge_since;
#define HOME_EDGE_DWELL_MS 450
#define HOME_MERGE_DWELL_MS 1000

static int home_edge_zone(void)
{
    int e = SDP(28);
    if(e < SDP(16)) e = SDP(16);
    if(e > SDP(40)) e = SDP(40);
    if(e < 1) e = 1;
    return e;
}

static int home_item_of_app(int ai)
{
    for(int i = 0; i < folder_base; i++)
        if(item_ai[i] == ai) return i;
    return -1;
}

static void home_jiggle_offset(int idx, int *dx, int *dy)
{
    int ph = home_edit_jiggle_bucket;
    if(ph < 0) ph = (int)(home_now_ms() / 90);
    int amp = SDP(1);
    if(amp < 1) amp = 1;
    int sx = ((idx + ph) & 1) ? amp : -amp;
    int sy = (((idx >> 1) + (ph >> 1)) & 1) ? (amp / 2) : -(amp / 2);
    *dx = sx;
    *dy = sy;
}

static void home_drag_restore_snapshot(void)
{
    for(int i = 0; i < home_nitems && i < HOME_MAX_ITEMS; i++) {
        item_page[i] = home_drag_snap_page[i];
        item_row[i] = home_drag_snap_row[i];
        item_col[i] = home_drag_snap_col[i];
    }
    home_model_pages = home_drag_snap_pages;
}

static void home_drag_apply_preview(const home_grid_t *g)
{
    if(home_drag_item < 0 || home_drag_item >= home_nitems) return;
    int drag = home_drag_item;
    home_drag_restore_snapshot();
    item_page[drag] = -1;
    if(home_drag_target_valid) {
        int tp = home_drag_target_page;
        int tr = home_drag_target_row;
        int tc = home_drag_target_col;
        home_model_pages = (tp >= home_drag_snap_pages) ? tp + 1
                                                       : home_drag_snap_pages;
        if(home_drag_merge_ready) {
            home_layout_gen++;
            return;
        }
        if(tp == home_drag_orig_page) {
            int s = home_drag_orig_row * g->cols + home_drag_orig_col;
            int t = tr * g->cols + tc;
            if(t != s) {
                int occupant = -1;
                for(int i = 0; i < home_nitems; i++) {
                    if(i == drag) continue;
                    if(home_drag_snap_page[i] == tp &&
                       home_drag_snap_row[i] == tr &&
                       home_drag_snap_col[i] == tc) {
                        occupant = i;
                        break;
                    }
                }
                if(occupant >= 0) {
                    int cells[64], its[64], n = 0;
                    if(s < t) {
                        for(int c = s + 1; c <= t; c++) {
                            int r = c / g->cols, co = c % g->cols;
                            for(int i = 0; i < home_nitems; i++) {
                                if(i == drag) continue;
                                if(home_drag_snap_page[i] == tp &&
                                   home_drag_snap_row[i] == r &&
                                   home_drag_snap_col[i] == co) {
                                    cells[n] = c; its[n] = i; n++;
                                    break;
                                }
                            }
                        }
                        int prev = s;
                        for(int j = 0; j < n; j++) {
                            item_page[its[j]] = tp;
                            item_row[its[j]] = prev / g->cols;
                            item_col[its[j]] = prev % g->cols;
                            prev = cells[j];
                        }
                    } else {
                        for(int c = t; c < s; c++) {
                            int r = c / g->cols, co = c % g->cols;
                            for(int i = 0; i < home_nitems; i++) {
                                if(i == drag) continue;
                                if(home_drag_snap_page[i] == tp &&
                                   home_drag_snap_row[i] == r &&
                                   home_drag_snap_col[i] == co) {
                                    cells[n] = c; its[n] = i; n++;
                                    break;
                                }
                            }
                        }
                        for(int j = 0; j < n; j++) {
                            int nc = (j + 1 < n) ? cells[j + 1] : s;
                            item_page[its[j]] = tp;
                            item_row[its[j]] = nc / g->cols;
                            item_col[its[j]] = nc % g->cols;
                        }
                    }
                }
            }
        } else {
            int occupant = -1;
            for(int i = 0; i < home_nitems; i++) {
                if(i == drag) continue;
                if(home_drag_snap_page[i] == tp &&
                   home_drag_snap_row[i] == tr &&
                   home_drag_snap_col[i] == tc) {
                    occupant = i;
                    break;
                }
            }
            if(occupant >= 0 && home_drag_orig_page >= 0) {
                item_page[occupant] = home_drag_orig_page;
                item_row[occupant] = home_drag_orig_row;
                item_col[occupant] = home_drag_orig_col;
            }
        }
    }
    home_layout_gen++;
}

static int home_drag_map_cell(const home_grid_t *g, int x, int y,
                              int *row, int *col)
{
    int fy = hpage_first(g, home_page);
    int rows = hpage_rows(g, home_page);
    int cellw = g->icon + g->gap;
    int x0 = g->margin;
    int x1 = g->margin + g->cols * cellw;
    int y1 = fy + rows * g->pitch;
    if(y < fy - g->gap / 2 || y >= y1) return 0;
    int c;
    int edge = home_edge_zone();
    if(x >= x0 && x < x1) c = (x - x0) / cellw;
    else if(x < edge) c = 0;
    else if(x >= SW() - edge) c = g->cols - 1;
    else return 0;
    if(c < 0) c = 0;
    if(c >= g->cols) c = g->cols - 1;
    int r = (y - fy) / g->pitch;
    if(r < 0) r = 0;
    if(r >= rows) r = rows - 1;
    *row = r;
    *col = c;
    return 1;
}

static void home_drag_set_target(const home_grid_t *g, int valid,
                                 int row, int col, int force)
{
    if(home_drag_ai < 0) return;
    int page = home_page;
    if(!force && valid == home_drag_target_valid &&
       (!valid || (page == home_drag_target_page &&
                   row == home_drag_target_row &&
                   col == home_drag_target_col)))
        return;
    int hover = -1;
    if(valid && !home_drag_from_dock) {
        for(int i = 0; i < home_nitems; i++) {
            if(i == home_drag_item) continue;
            if(home_drag_snap_page[i] == page &&
               home_drag_snap_row[i] == row &&
               home_drag_snap_col[i] == col) {
                hover = i;
                break;
            }
        }
    }
    home_drag_target_valid = valid;
    home_drag_target_page = page;
    home_drag_target_row = row;
    home_drag_target_col = col;
    if(!valid || hover != home_drag_hover_item) {
        home_drag_hover_item = hover;
        home_drag_hover_since = home_now_ms();
        home_drag_merge_ready = 0;
    }
    if(valid && !home_drag_from_dock && hover >= folder_base)
        home_drag_merge_ready = 1;
    if(home_drag_item >= 0)
        home_drag_apply_preview(g);
    home_bg_invalidate();
    shell_dirty = 1;
}

static void home_layout_write(const home_grid_t *g)
{
    home_items_build();
    FILE *f = fopen(HOME_LAYOUT_FILE, "w");
    if(f) {
        for(int idx = 0; idx < home_nitems; idx++) {
            if(item_page[idx] < 0) continue;
            char key[96];
            home_item_key(idx, key, sizeof(key));
            fprintf(f, "%d %d %d %s\n", item_page[idx], item_row[idx],
                    item_col[idx], key);
        }
        fflush(f);
        fsync(fileno(f));
        fclose(f);
    }
    FILE *ho = fopen("/opt/state/home_order", "w");
    if(ho) {
        char seen[MAX_APPS];
        memset(seen, 0, sizeof(seen));
        for(int p = 0; p < home_model_pages; p++) {
            int rows = hpage_rows(g, p);
            for(int r = 0; r < rows; r++) {
                for(int c = 0; c < g->cols; c++) {
                    for(int idx = 0; idx < folder_base &&
                                    idx < home_nitems; idx++) {
                        if(item_page[idx] == p && item_row[idx] == r &&
                           item_col[idx] == c) {
                            int ai = item_ai[idx];
                            if(ai >= 0 && ai < napps && !seen[ai]) {
                                fprintf(ho, "%s\n", apps[ai].id);
                                seen[ai] = 1;
                            }
                            break;
                        }
                    }
                }
            }
        }
        for(int ai = 0; ai < napps; ai++)
            if(!seen[ai]) fprintf(ho, "%s\n", apps[ai].id);
        fflush(ho);
        fclose(ho);
    }
}

static void home_drag_clear_state(void)
{
    home_drag_ai = -1;
    home_drag_item = -1;
    home_drag_target_valid = 0;
    home_drag_merge_ready = 0;
    home_drag_hover_item = -1;
    drag_edge_dir = 0;
    home_drag_from_dock = 0;
    home_drag_dock_orig = -1;
    home_drag_dock_over = 0;
    home_drag_dock_slot = -1;
    home_drag_dock_swap = -1;
    for(int s = 0; s < HOME_DOCK_SLOTS; s++)
        home_drag_dock_preview[s] = dock_idx[s];
}

static int home_item_at_slot(int page, int row, int col)
{
    for(int i = 0; i < home_nitems && i < HOME_MAX_ITEMS; i++)
        if(item_page[i] == page && item_row[i] == row &&
           item_col[i] == col)
            return i;
    return -1;
}

static void home_layout_update_for_dock(const char *remove_key,
                                        const char *add_key,
                                        int page, int row, int col)
{
    struct { int page, row, col; char key[96]; } sl[256];
    int n = 0;
    FILE *f = fopen(HOME_LAYOUT_FILE, "r");
    if(f) {
        char line[256];
        while(n < 256 && fgets(line, sizeof(line), f)) {
            if(line[0] == '#' || line[0] == '\n' || line[0] == '\r')
                continue;
            int pp = 0, rr = 0, cc = 0;
            char key[96] = "";
            if(sscanf(line, "%d %d %d %95[^\n]", &pp, &rr, &cc, key) < 4)
                continue;
            size_t l = strlen(key);
            while(l && (key[l - 1] == ' ' || key[l - 1] == '\t' ||
                        key[l - 1] == '\r' || key[l - 1] == '\n'))
                key[--l] = 0;
            if(!key[0]) continue;
            if(remove_key && remove_key[0] && !strcmp(key, remove_key))
                continue;
            if(add_key && add_key[0] && !strcmp(key, add_key))
                continue;
            sl[n].page = pp;
            sl[n].row = rr;
            sl[n].col = cc;
            snprintf(sl[n].key, sizeof(sl[n].key), "%s", key);
            n++;
        }
        fclose(f);
    }
    if(add_key && add_key[0] && n < 256) {
        sl[n].page = page;
        sl[n].row = row;
        sl[n].col = col;
        snprintf(sl[n].key, sizeof(sl[n].key), "%s", add_key);
        n++;
    }
    FILE *o = fopen(HOME_LAYOUT_FILE ".tmp", "w");
    if(o) {
        for(int i = 0; i < n; i++)
            fprintf(o, "%d %d %d %s\n", sl[i].page, sl[i].row,
                    sl[i].col, sl[i].key);
        fflush(o);
        fsync(fileno(o));
        fclose(o);
        rename(HOME_LAYOUT_FILE ".tmp", HOME_LAYOUT_FILE);
    }
    home_model_invalidate();
    home_bg_invalidate();
}

static int home_dock_zone_slot(const home_grid_t *g, int x, int y)
{
    if(!g) return -1;
    if(y < g->dock_top - SDP(8) || y > SH()) return -1;
    if(x < 0 || x > SW()) return -1;
    int dm = vq_hw(8);
    int wd = SW() - 2 * dm;
    if(wd <= 0) return -1;
    int s = (x - dm) * HOME_DOCK_SLOTS / wd;
    if(s < 0) s = 0;
    if(s >= HOME_DOCK_SLOTS) s = HOME_DOCK_SLOTS - 1;
    return s;
}

/* Build the live dock preview for the current finger position.
 *  - grid -> dock with a free slot: insert placeholder at target slot,
 *    shifting icons right to open the space.
 *  - grid -> full dock: replace target slot with placeholder and remember
 *    the displaced icon (it moves to the dragged icon's old grid cell).
 *  - dock -> dock: remove dragged icon and insert placeholder at target.
 *  - dock -> outside dock: placeholder stays at the original slot. */
static void home_drag_dock_update(const home_grid_t *g, int x, int y,
                                  int force)
{
    if(home_drag_ai < 0) return;
    int slot = home_dock_zone_slot(g, x, y);
    int over = slot >= 0;
    int ns = over ? slot : -1;
    int arr[HOME_DOCK_SLOTS];
    for(int i = 0; i < HOME_DOCK_SLOTS; i++)
        arr[i] = home_drag_dock_snap[i];
    int swap = -1;
    if(home_drag_from_dock) {
        int orig = home_drag_dock_orig;
        if(over) {
            if(orig >= 0 && orig < HOME_DOCK_SLOTS) {
                for(int i = orig; i < HOME_DOCK_SLOTS - 1; i++)
                    arr[i] = arr[i + 1];
                arr[HOME_DOCK_SLOTS - 1] = -1;
            }
            for(int i = 0; i < HOME_DOCK_SLOTS; i++)
                if(arr[i] == home_drag_ai) {
                    for(int j = i; j < HOME_DOCK_SLOTS - 1; j++)
                        arr[j] = arr[j + 1];
                    arr[HOME_DOCK_SLOTS - 1] = -1;
                    break;
                }
            for(int i = HOME_DOCK_SLOTS - 1; i > slot; i--)
                arr[i] = arr[i - 1];
            arr[slot] = HOME_DOCK_PLACEHOLDER;
        } else if(orig >= 0 && orig < HOME_DOCK_SLOTS) {
            arr[orig] = HOME_DOCK_PLACEHOLDER;
        }
    } else if(over) {
        int free_slot = -1;
        for(int i = 0; i < HOME_DOCK_SLOTS; i++)
            if(arr[i] < 0 &&
               (free_slot < 0 ||
                (i > slot ? i - slot : slot - i) <
                (free_slot > slot ? free_slot - slot : slot - free_slot)))
                free_slot = i;
        if(free_slot >= 0) {
            /* Slide the nearest empty slot to the drop position, moving the
             * icons in between one step; every existing icon is preserved. */
            if(free_slot < slot) {
                for(int i = free_slot; i < slot; i++)
                    arr[i] = arr[i + 1];
            } else if(free_slot > slot) {
                for(int i = free_slot; i > slot; i--)
                    arr[i] = arr[i - 1];
            }
            arr[slot] = HOME_DOCK_PLACEHOLDER;
        } else {
            swap = arr[slot];
            arr[slot] = HOME_DOCK_PLACEHOLDER;
        }
    }
    int changed = force || over != home_drag_dock_over ||
                  ns != home_drag_dock_slot || swap != home_drag_dock_swap ||
                  memcmp(arr, home_drag_dock_preview, sizeof(arr)) != 0;
    home_drag_dock_over = over;
    home_drag_dock_slot = ns;
    home_drag_dock_swap = swap;
    memcpy(home_drag_dock_preview, arr, sizeof(arr));
    if(changed) shell_dirty = 1;
}

void home_drag_begin(int ai, int x, int y)
{
    if(ai < 0 || ai >= napps) return;
    if(nv_read_int("/opt/state/home_locklayout", 0)) return;
    home_grid_t g;
    home_grid(&g);
    home_items_build();
    int dslot = home_dock_slot_of(ai);
    int idx = dslot < 0 ? home_item_of_app(ai) : -1;
    if(dslot < 0 && idx < 0) return;
    home_edit_mode = 1;
    home_edit_jiggle_bucket = -1;
    home_drag_ai = ai;
    home_drag_from_dock = dslot >= 0;
    home_drag_dock_orig = dslot;
    home_drag_dock_over = 0;
    home_drag_dock_slot = -1;
    home_drag_dock_swap = -1;
    for(int s = 0; s < HOME_DOCK_SLOTS; s++) {
        home_drag_dock_snap[s] = dock_idx[s];
        home_drag_dock_preview[s] = dock_idx[s];
    }
    home_drag_item = dslot >= 0 ? -1 : idx;
    home_drag_x = x;
    home_drag_y = y;
    home_drag_snap_pages = home_model_pages;
    for(int i = 0; i < home_nitems && i < HOME_MAX_ITEMS; i++) {
        home_drag_snap_page[i] = item_page[i];
        home_drag_snap_row[i] = item_row[i];
        home_drag_snap_col[i] = item_col[i];
    }
    if(dslot >= 0) {
        home_drag_orig_page = -1;
        home_drag_orig_row = 0;
        home_drag_orig_col = 0;
    } else {
        home_drag_orig_page = item_page[idx];
        home_drag_orig_row = item_row[idx];
        home_drag_orig_col = item_col[idx];
    }
    home_drag_target_valid = 0;
    home_drag_target_page = home_page;
    home_drag_target_row = dslot >= 0 ? 0 : home_drag_orig_row;
    home_drag_target_col = dslot >= 0 ? 0 : home_drag_orig_col;
    home_drag_merge_ready = 0;
    home_drag_hover_item = -1;
    home_drag_hover_since = home_now_ms();
    if(dslot >= 0) {
        drag_edge_dir = 0;
        home_drag_set_target(&g, 0, 0, 0, 1);
        home_drag_dock_update(&g, x, y, 1);
    } else {
        int edge = home_edge_zone();
        drag_edge_dir = (x < edge) ? -1 : (x >= SW() - edge ? 1 : 0);
        drag_edge_since = home_now_ms();
        home_drag_dock_update(&g, x, y, 1);
        int row = 0, col = 0;
        int valid = home_drag_map_cell(&g, x, y, &row, &col);
        home_drag_set_target(&g, valid, row, col, 1);
    }
    home_bg_invalidate();
    shell_vibrate(16);
    shell_dirty = 1;
}

void home_drag_move(int x, int y)
{
    if(home_drag_ai < 0) return;
    home_drag_x = x;
    home_drag_y = y;
    home_grid_t g;
    home_grid(&g);
    int slot = home_dock_zone_slot(&g, x, y);
    if(slot >= 0) {
        home_drag_set_target(&g, 0, 0, 0, 0);
        home_drag_dock_update(&g, x, y, 0);
        drag_edge_dir = 0;
    } else {
        home_drag_dock_update(&g, x, y, 0);
        int row = 0, col = 0;
        int valid = home_drag_map_cell(&g, x, y, &row, &col);
        if(home_drag_from_dock && valid) {
            int oi = home_item_at_slot(home_page, row, col);
            if(oi >= folder_base)
                valid = 0;
        }
        home_drag_set_target(&g, valid, row, col, 0);
        if(home_drag_from_dock) {
            drag_edge_dir = 0;
        } else {
            int edge = home_edge_zone();
            int dir = (x < edge) ? -1 : (x >= SW() - edge ? 1 : 0);
            if(dir != drag_edge_dir) {
                drag_edge_dir = dir;
                drag_edge_since = home_now_ms();
            }
        }
    }
    shell_dirty = 1;
}

void home_drag_end(int x, int y)
{
    int ai = home_drag_ai;
    if(ai < 0) {
        home_drag_clear_state();
        return;
    }
    home_drag_x = x;
    home_drag_y = y;
    home_grid_t g;
    home_grid(&g);
    int from_dock = home_drag_from_dock;
    int orig_slot = home_drag_dock_orig;
    home_drag_dock_update(&g, x, y, 1);
    int dock_over = home_drag_dock_over;
    int preview[HOME_DOCK_SLOTS];
    for(int s = 0; s < HOME_DOCK_SLOTS; s++)
        preview[s] = home_drag_dock_preview[s];
    int swap_ai = home_drag_dock_swap;

    if(from_dock) {
        if(dock_over) {
            for(int s = 0; s < HOME_DOCK_SLOTS; s++)
                dock_idx[s] = preview[s] == HOME_DOCK_PLACEHOLDER ? ai
                                                                 : preview[s];
            shell_dock_save();
            home_bg_invalidate();
            home_drag_clear_state();
            shell_vibrate(14);
            shell_dirty = 1;
            return;
        }
        int row = 0, col = 0;
        int valid = home_drag_map_cell(&g, x, y, &row, &col);
        int occ = -1;
        if(valid) {
            int oi = home_item_at_slot(home_page, row, col);
            if(oi >= folder_base)
                valid = 0;
            else if(oi >= 0)
                occ = item_ai[oi];
        }
        if(valid) {
            home_layout_write(&g);
            if(orig_slot >= 0 && orig_slot < HOME_DOCK_SLOTS)
                dock_idx[orig_slot] = occ;
            shell_dock_save();
            char add_key[96], rem_key[96] = "";
            snprintf(add_key, sizeof(add_key), "%s", apps[ai].id);
            if(occ >= 0)
                snprintf(rem_key, sizeof(rem_key), "%s", apps[occ].id);
            home_layout_update_for_dock(rem_key[0] ? rem_key : NULL,
                                        add_key, home_page, row, col);
            home_drag_clear_state();
            shell_vibrate(14);
            shell_dirty = 1;
            return;
        }
        home_drag_clear_state();
        home_bg_invalidate();
        shell_dirty = 1;
        return;
    }

    if(dock_over) {
        int orig_page = home_drag_orig_page, orig_row = home_drag_orig_row,
            orig_col = home_drag_orig_col;
        home_drag_restore_snapshot();
        home_layout_write(&g);
        for(int s = 0; s < HOME_DOCK_SLOTS; s++)
            dock_idx[s] = preview[s] == HOME_DOCK_PLACEHOLDER ? ai
                                                             : preview[s];
        shell_dock_save();
        char rem_key[96], add_key[96] = "";
        snprintf(rem_key, sizeof(rem_key), "%s", apps[ai].id);
        if(swap_ai >= 0 && swap_ai < napps && orig_page >= 0) {
            int sfi = vq_app_in_folder(swap_ai);
            if(sfi >= 0)
                (void)vq_folder_remove_app(sfi, swap_ai);
            snprintf(add_key, sizeof(add_key), "%s", apps[swap_ai].id);
            home_layout_update_for_dock(rem_key, add_key, orig_page,
                                        orig_row, orig_col);
        } else {
            home_layout_update_for_dock(rem_key, NULL, 0, 0, 0);
        }
        home_drag_clear_state();
        home_model_invalidate();
        home_bg_invalidate();
        shell_vibrate(14);
        shell_dirty = 1;
        return;
    }

    /* Grid -> grid move (unchanged behavior). */
    int row = 0, col = 0;
    int valid = home_drag_map_cell(&g, x, y, &row, &col);
    home_drag_set_target(&g, valid, row, col, 0);
    int was_valid = home_drag_target_valid;
    int tp = home_drag_target_page, tr = home_drag_target_row,
        tc = home_drag_target_col;
    int merge = home_drag_merge_ready;
    int hover = home_drag_hover_item;
    int item = home_drag_item;
    home_drag_clear_state();
    home_bg_invalidate();
    if(merge && hover >= 0 && hover < home_nitems && ai >= 0 && ai < napps) {
        home_drag_restore_snapshot();
        home_layout_write(&g);
        if(hover < folder_base) {
            int aj = item_ai[hover];
            if(aj != ai) {
                vq_folder_create(ai, aj);
                shell_vibrate(18);
            }
        } else {
            int fi = hover - folder_base;
            if(vq_folder_add(fi, ai) == 0) {
                shell_toast("Đã thêm vào %s", vq_folder_name(fi));
                shell_vibrate(14);
            }
        }
        home_model_invalidate();
        home_bg_invalidate();
        home_grid_t g2;
        home_grid(&g2);
        home_layout_write(&g2);
        home_model_invalidate();
        home_bg_invalidate();
        shell_dirty = 1;
        return;
    }
    if(was_valid && item >= 0 && item < home_nitems) {
        item_page[item] = tp;
        item_row[item] = tr;
        item_col[item] = tc;
        int maxp = 1;
        for(int i = 0; i < home_nitems; i++)
            if(item_page[i] >= maxp) maxp = item_page[i] + 1;
        home_model_pages = maxp;
        home_layout_write(&g);
        home_model_invalidate();
        home_bg_invalidate();
        shell_vibrate(14);
        shell_dirty = 1;
        return;
    }
    home_drag_restore_snapshot();
    home_model_invalidate();
    home_bg_invalidate();
    shell_dirty = 1;
}

void vq_home_edit_begin(void)
{
    home_edit_mode = 1;
    home_edit_jiggle_bucket = -1;
    shell_vibrate(12);
    shell_dirty = 1;
}

void vq_home_edit_exit(void)
{
    if(home_drag_ai >= 0) {
        home_drag_restore_snapshot();
        home_drag_clear_state();
        home_model_invalidate();
        home_bg_invalidate();
    }
    home_edit_mode = 0;
    home_edit_jiggle_bucket = -1;
    shell_dirty = 1;
}

int vq_home_edit_active(void) { return home_edit_mode; }
int vq_home_drag_active(void) { return home_drag_ai >= 0; }

int vq_home_edit_done_hit(int x, int y)
{
    if(!home_edit_mode) return 0;
    home_grid_t g;
    home_grid(&g);
    int pw = SDP(78), ph = SDP(34);
    int px = SW() - g.margin - pw;
    int py = nv_status_height() + SDP(6);
    return x >= px && x < px + pw && y >= py && y < py + ph;
}

int vq_home_anim_tick(void)
{
    if(shell_screen != S_HOME) return 0;
    int dirty = 0;
    int64_t now = home_now_ms();
    if(home_drag_ai >= 0 && home_drag_item >= 0) {
        if(drag_edge_dir != 0 &&
           now - drag_edge_since >= HOME_EDGE_DWELL_MS) {
            home_grid_t g;
            home_grid(&g);
            int switched = 0;
            if(drag_edge_dir > 0) {
                if(home_page + 1 < home_model_pages) {
                    home_page++;
                    switched = 1;
                } else if(home_model_pages < HOME_MAX_PAGES) {
                    home_model_pages++;
                    home_page = home_model_pages - 1;
                    switched = 1;
                }
            } else if(home_page > 0) {
                home_page--;
                switched = 1;
            }
            drag_edge_dir = 0;
            drag_edge_since = now;
            if(switched) {
                int row = 0, col = 0;
                int valid = home_drag_map_cell(&g, home_drag_x,
                                               home_drag_y, &row, &col);
                home_drag_set_target(&g, valid, row, col, 1);
                home_bg_invalidate();
                shell_vibrate(8);
                dirty = 1;
            }
        }
        if(home_drag_target_valid && !home_drag_merge_ready &&
           home_drag_hover_item >= 0 &&
           home_drag_hover_item < folder_base &&
           now - home_drag_hover_since >= HOME_MERGE_DWELL_MS) {
            home_drag_merge_ready = 1;
            home_grid_t g;
            home_grid(&g);
            home_drag_apply_preview(&g);
            home_bg_invalidate();
            shell_vibrate(10);
            dirty = 1;
        }
    }
    if(home_edit_mode && home_drag_ai < 0) {
        int bucket = (int)(now / 90);
        if(bucket != home_edit_jiggle_bucket) {
            home_edit_jiggle_bucket = bucket;
            dirty = 1;
        }
    }
    return dirty;
}

/* ---------- recents carousel ---------- */
int vq_rec_page;

struct rcard {
    const char *name;
    int ai;
    int job;
    int recent_k;
};

static int recents_collect(struct rcard *cards, int max)
{
    int nc = 0;
    for(int j = 0; j < shell_njobs && nc < max; j++) {
        int ai = app_find(shell_jobs[j].id);
        cards[nc].name = ai >= 0 ? apps[ai].name : shell_jobs[j].id;
        cards[nc].ai = ai;
        cards[nc].job = 1;
        cards[nc].recent_k = -1;
        nc++;
    }
    for(int k = 0; k < nrecent && nc < max; k++) {
        if(shell_job_find(recent_ids[k]) >= 0) continue;
        int ai = app_find(recent_ids[k]);
        cards[nc].name = ai >= 0 ? apps[ai].name : recent_ids[k];
        cards[nc].ai = ai;
        cards[nc].job = 0;
        cards[nc].recent_k = k;
        nc++;
    }
    return nc;
}

vqe_node_t *vq_build_recents(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    wall_dim(root, 170);

    /* title chip */
    const char *ttl = "Ứng dụng gần đây";
    int chipw = SDP(240), chiph = SDP(40);
    int chipx = SW() / 2 - chipw / 2;
    vq_fill(root, chipx, SDP(46), chipw, chiph, P->card, 220, chiph / 2);
    vq_icon(root, shell_icon_cp("apps"), chipx + SDP(14),
            SDP(46) + (chiph - SDP(18)) / 2, SDP(18), P->ink2);
    vqe_node_t *t = vq_lab(root, ttl, SDP(15), P->ink, VQE_TEXT_LEFT);
    vq_text_in(t, chipx + SDP(40), SDP(46), chipw - SDP(52), chiph, VQE_TEXT_LEFT);

    if(nv_read_int("/opt/state/recents_mem", 0)) {
        long total = 0, avail = 0;
        FILE *mf = fopen("/proc/meminfo", "r");
        char line[128];
        while(mf && fgets(line, sizeof(line), mf)) {
            if(!strncmp(line, "MemTotal:", 9)) total = atol(line + 9);
            else if(!strncmp(line, "MemAvailable:", 13)) avail = atol(line + 13);
        }
        if(mf) fclose(mf);
        if(total > 0) {
            char mem[80];
            snprintf(mem, sizeof(mem), "RAM trống %d%% · %ld MB",
                     (int)(avail * 100 / total), avail / 1024);
            vqe_node_t *ml = vq_lab(root, mem, SDP(12), P->ink3, VQE_TEXT_CENTER);
            vq_text_in(ml, 0, SDP(92), SW(), SDP(20), VQE_TEXT_CENTER);
        }
    }

    struct rcard cards[16];
    int nc = recents_collect(cards, 16);
    if(vq_rec_page >= nc) vq_rec_page = nc > 0 ? nc - 1 : 0;
    if(vq_rec_page < 0) vq_rec_page = 0;

    if(nc == 0) {
        vqe_node_t *empty = vq_lab(root, "Chưa có ứng dụng nào được mở",
                                   SDP(15), P->ink2, VQE_TEXT_CENTER);
        vq_text_in(empty, 0, SH() / 2 - SDP(40), SW(), SDP(28), VQE_TEXT_CENTER);
    }

    int cw = SW() * 64 / 100, ch = SH() * 50 / 100;
    int stride = cw + SDP(16);
    int cy = SDP(150) + (SH() - SDP(150) - SDP(170)) / 2 - ch / 2;
    int cx0 = (SW() - cw) / 2;
    for(int i = 0; i < nc; i++) {
        int x = cx0 + (i - vq_rec_page) * stride;
        if(x + cw < -SDP(24) || x > SW() + SDP(24)) continue;
        int center = i == vq_rec_page;
        int opa = center ? 245 : 150;

        vq_fill(root, x, cy, cw, ch, P->card, opa, SDP(24));

        /* header: icon + name */
        int ps = SDP(30);
        if(cards[i].ai < 0 || !vq_app_has_icon(cards[i].ai))
            vq_app_plate(root, cards[i].ai, x + SDP(12), cy + SDP(10), ps);
        if(cards[i].ai >= 0)
            vq_app_icon(root, cards[i].ai, x + SDP(12), cy + SDP(10), ps, C(0xFFFFFF));
        else
            vq_icon(root, shell_icon_cp("apps"), x + SDP(12), cy + SDP(10), ps, C(0xFFFFFF));
        vqe_node_t *nm = vq_lab(root, cards[i].name, SDP(15), P->ink, VQE_TEXT_LEFT);
        vq_text_in(nm, x + SDP(50), cy + SDP(12), cw - SDP(66), SDP(28), VQE_TEXT_LEFT);

        /* body */
        int big = SDP(84);
        if(cards[i].ai >= 0)
            vq_app_icon(root, cards[i].ai, x + cw / 2 - big / 2,
                        cy + ch / 2 - big / 2 - SDP(10), big, P->ink);
        vqe_node_t *sub = vq_lab(root, cards[i].job ? "Đang chạy" : "Gần đây",
                                 SDP(12), cards[i].job ? P->good : P->ink3,
                                 VQE_TEXT_CENTER);
        vq_text_in(sub, x, cy + ch - SDP(42), cw, SDP(20), VQE_TEXT_CENTER);

        /* open */
        if(cards[i].ai >= 0) {
            vqe_node_t *hit = vq_nd(root);
            vq_box(hit, x, cy, cw - SDP(48), ch);
            hit->style.radius = SDP(24);
            vqe_node_set_tap(hit, vq_app_tap, (void *)(intptr_t)cards[i].ai);
        }
        /* close */
        vqe_node_t *xb = vq_lab(root, "×", SDP(20), P->ink2, VQE_TEXT_CENTER);
        vq_text_in(xb, x + cw - SDP(44), cy + SDP(4), SDP(40), SDP(40), VQE_TEXT_CENTER);
        if(cards[i].job)
            vqe_node_set_tap(xb, vq_close_job, (void *)(intptr_t)cards[i].ai);
        else
            vqe_node_set_tap(xb, vq_close_recent, (void *)(intptr_t)cards[i].recent_k);
    }

    /* close all */
    int bx = SW() / 2, by = SH() - SDP(120);
    vq_fill(root, bx - SDP(30), by - SDP(30), SDP(60), SDP(60), P->card, 220, SDP(30));
    vqe_node_t *xall = vq_lab(root, "×", SDP(30), P->ink, VQE_TEXT_CENTER);
    vq_text_in(xall, bx - SDP(30), by - SDP(30), SDP(60), SDP(60), VQE_TEXT_CENTER);
    vqe_node_set_tap(xall, vq_action, (void *)(intptr_t)A_CLEAR_ALL);
    vqe_node_t *cl = vq_lab(root, "Đóng tất cả", SDP(13), P->ink2, VQE_TEXT_CENTER);
    vq_text_in(cl, 0, by + SDP(36), SW(), SDP(22), VQE_TEXT_CENTER);
    vqe_node_set_tap(cl, vq_action, (void *)(intptr_t)A_CLEAR_ALL);

    vq_toast(root);
    return root;
}

/* Keep shell caches and the wallpaper widget in step with the Wallpaper app
 * and any CLI/external apply.  Polls file identity (inode/mtime/size) of the
 * home+lock wallpaper state at most every 500 ms and reloads on change. */
int vq_wallpaper_poll(void)
{
    static int64_t last_check;
    static char last_sig[256];
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    int64_t now = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    if(last_check && now - last_check < 500)
        return 0;
    last_check = now;

    static const char *paths[] = {
        "/opt/state/wallpaper.jpg",
        "/opt/state/wallpaper_live.pack",
        "/opt/state/wallpaper_home.info",
        "/opt/state/lock_wallpaper.jpg",
        "/opt/state/lock_wallpaper_live.pack",
        "/opt/state/lock_wallpaper.info",
    };
    char sig[256];
    int off = 0;
    sig[0] = 0;
    for(size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        struct stat st;
        long mt = 0, sz = 0, ino = 0;
        if(stat(paths[i], &st) == 0) {
            mt = (long)st.st_mtime;
            sz = (long)st.st_size;
            ino = (long)st.st_ino;
        }
        int n = snprintf(sig + off, sizeof(sig) - (size_t)off, "%ld:%ld:%ld;",
                         mt, sz, ino);
        if(n < 1 || off + n >= (int)sizeof(sig))
            break;
        off += n;
    }
    int changed = last_sig[0] && strcmp(sig, last_sig) != 0;
    snprintf(last_sig, sizeof(last_sig), "%s", sig);
    if(changed) {
        shell_wallpaper_reload();
        home_bg_invalidate();
    }
    return changed;
}
#ifdef NOVA_SHELL_HOST
int vq_home_host_wallpaper_test(void)
{
    int fails = 0;
    /* 1. Widget toggle persists and is included in the home grid model. */
    FILE *f = fopen("/opt/state/home_w_wallpaper", "w");
    if(f) {
        fputs("0\n", f);
        fclose(f);
    } else {
        fails++;
    }
    vq_widget_toggle(4);
    if(nv_read_int("/opt/state/home_w_wallpaper", 0) != 1) fails++;
    home_grid_t g;
    home_grid(&g);
    if(!g.wid_wallpaper || g.wid_count < 1) fails++;

    /* 2. Widget tap / home context action launches the Wallpaper app. */
    pending_launch = -1;
    vq_action(NULL, (void *)(intptr_t)A_WALLPAPER_EDIT);
    int wi = app_find("wallpaper");
    if(wi < 0 || pending_launch != wi) fails++;
    pending_launch = -1;

    /* 3. External/app metadata changes trigger a wallpaper reload. */
    unlink("/opt/state/wallpaper_home.info");
    vq_wallpaper_poll();
    unsigned gen = shell_wallpaper_generation();
    FILE *wf = fopen("/opt/state/wallpaper_home.info", "w");
    if(wf) {
        fputs("mode=static\nkind=image\n"
              "source=/opt/storage/Pictures/sync-test.jpg\n", wf);
        fclose(wf);
    } else {
        fails++;
    }
    usleep(600 * 1000);
    if(!vq_wallpaper_poll()) fails++;
    if(shell_wallpaper_generation() == gen) fails++;

    /* 4. Toggling off persists. */
    vq_widget_toggle(4);
    if(nv_read_int("/opt/state/home_w_wallpaper", 0) != 0) fails++;
    return fails;
}

int vq_home_host_dock_test(void)
{
    int fails = 0;
    shell_screen = S_HOME;
    home_page = 0;
    home_edit_mode = 0;
    home_drag_clear_state();
    home_model_invalidate();
    home_bg_invalidate();
    home_grid_t g;
    home_grid(&g);
    home_items_build();
    int dm = vq_hw(8);
    int dcy = g.dock_top + (g.dock_h - g.icon) / 2 + g.icon / 2;
#define HT_DX(s) (dm + (SW() - 2 * dm) * (2 * (s) + 1) / 8)
    int nd = 0;
    for(int s = 0; s < HOME_DOCK_SLOTS; s++)
        if(dock_idx[s] >= 0) nd++;
    if(nd != 4) {
        fprintf(stderr, "dock test: expected full dock, got %d\n", nd);
        return 5;
    }
    int gi = -1;
    for(int i = 0; i < folder_base; i++)
        if(item_page[i] == 0 && item_ai[i] >= 0) { gi = i; break; }
    if(gi < 0) { fprintf(stderr, "dock test: no grid app\n"); return 6; }
    int ai = item_ai[gi];
    int op = item_page[gi], orow = item_row[gi], ocol = item_col[gi];
    int gy = hpage_first(&g, 0) + orow * g.pitch + g.icon / 2;
    int gx = g.margin + ocol * (g.icon + g.gap) + g.icon / 2;

    /* 1. Grid -> full dock: swap with target slot, occupant returns to the
     * dragged app's grid cell, dock stays at 4 unique apps + persisted. */
    int old1 = dock_idx[1];
    home_drag_begin(ai, gx, gy);
    if(home_drag_from_dock) fails++;
    home_drag_move(HT_DX(1), dcy);
    if(!home_drag_dock_over || home_drag_dock_slot != 1) fails++;
    if(home_drag_dock_preview[1] != HOME_DOCK_PLACEHOLDER) fails++;
    if(home_drag_dock_swap != old1) fails++;
    home_drag_end(HT_DX(1), dcy);
    if(dock_idx[1] != ai) fails++;
    home_model_invalidate();
    home_bg_invalidate();
    home_grid(&g);
    home_items_build();
    int found = -1;
    for(int i = 0; i < folder_base; i++)
        if(item_ai[i] == old1) { found = i; break; }
    if(found < 0 ||
       item_page[found] != op || item_row[found] != orow ||
       item_col[found] != ocol) fails++;
    nd = 0;
    for(int i = 0; i < HOME_DOCK_SLOTS; i++) {
        if(dock_idx[i] >= 0) nd++;
        for(int j = 0; j < i; j++)
            if(dock_idx[i] >= 0 && dock_idx[i] == dock_idx[j]) fails++;
    }
    if(nd != 4) fails++;
    {
        FILE *df = fopen("/opt/state/home_dock", "r");
        if(!df) fails++;
        else {
            char line[96];
            for(int i = 0; i < HOME_DOCK_SLOTS; i++) {
                if(!fgets(line, sizeof(line), df)) { fails++; break; }
                char *nl = strpbrk(line, "\r\n");
                if(nl) *nl = 0;
                if(dock_idx[i] < 0) {
                    if(line[0]) fails++;
                } else if(strcmp(line, apps[dock_idx[i]].id)) fails++;
            }
            fclose(df);
        }
    }

    /* 2. Full-dock reorder: slot 0 -> slot 3 shifts others left. */
    int before[4];
    for(int i = 0; i < HOME_DOCK_SLOTS; i++) before[i] = dock_idx[i];
    home_drag_begin(before[0], HT_DX(0), dcy);
    if(!home_drag_from_dock || home_drag_dock_orig != 0) fails++;
    home_drag_move(HT_DX(3), dcy);
    if(!home_drag_dock_over || home_drag_dock_slot != 3) fails++;
    home_drag_end(HT_DX(3), dcy);
    int exp2[4] = { before[1], before[2], before[3], before[0] };
    for(int i = 0; i < HOME_DOCK_SLOTS; i++)
        if(dock_idx[i] != exp2[i]) fails++;

    /* 3. Dock -> occupied grid cell: swap app back to grid, target grid app
     * takes the dock slot. */
    home_model_invalidate();
    home_bg_invalidate();
    home_grid(&g);
    home_items_build();
    gi = -1;
    for(int i = 0; i < folder_base; i++)
        if(item_page[i] == 0 && item_ai[i] >= 0) { gi = i; break; }
    if(gi < 0) fails++;
    else {
        int da = dock_idx[0];
        int target_ai = item_ai[gi];
        int tgp = item_page[gi], tgr = item_row[gi], tgc = item_col[gi];
        int tx = g.margin + tgc * (g.icon + g.gap) + g.icon / 2;
        int ty = hpage_first(&g, tgp) + tgr * g.pitch + g.icon / 2;
        home_drag_begin(da, HT_DX(0), dcy);
        if(!home_drag_from_dock || home_drag_dock_orig != 0) fails++;
        home_drag_move(tx, ty);
        if(home_drag_dock_over) fails++;
        if(!home_drag_target_valid) fails++;
        home_drag_end(tx, ty);
        if(dock_idx[0] != target_ai) fails++;
        home_model_invalidate();
        home_bg_invalidate();
        home_grid(&g);
        home_items_build();
        found = -1;
        for(int i = 0; i < folder_base; i++)
            if(item_ai[i] == da) { found = i; break; }
        if(found < 0 || item_page[found] != tgp ||
           item_row[found] != tgr || item_col[found] != tgc) fails++;
    }

    /* 3b. If the current page has an empty cell, drag a dock icon there:
     * slot becomes empty and the icon moves to the grid cell. */
    home_model_invalidate();
    home_bg_invalidate();
    home_grid(&g);
    home_items_build();
    int ep = -1, er = -1, ec = -1;
    for(int r = 0; r < hpage_rows(&g, home_page) && ep < 0; r++)
        for(int c = 0; c < g.cols && ep < 0; c++)
            if(home_item_at_slot(home_page, r, c) < 0) {
                ep = home_page; er = r; ec = c;
            }
    if(ep >= 0) {
        int da = dock_idx[3];
        int ex = g.margin + ec * (g.icon + g.gap) + g.icon / 2;
        int ey = hpage_first(&g, ep) + er * g.pitch + g.icon / 2;
        home_drag_begin(da, HT_DX(3), dcy);
        home_drag_move(ex, ey);
        if(home_drag_dock_over || !home_drag_target_valid) fails++;
        home_drag_end(ex, ey);
        if(dock_idx[3] != -1) fails++;
        home_model_invalidate();
        home_bg_invalidate();
        home_grid(&g);
        home_items_build();
        found = -1;
        for(int i = 0; i < folder_base; i++)
            if(item_ai[i] == da) { found = i; break; }
        if(found < 0 || item_page[found] != ep ||
           item_row[found] != er || item_col[found] != ec) fails++;
    }

    /* 4. Ensure one empty dock slot (as after removing an icon), then drag a
     * grid icon over an occupied dock slot: nearest empty slides over and all
     * existing dock icons shift to open the target slot. */
    dock_idx[3] = -1;
    shell_dock_save();
    home_model_invalidate();
    home_bg_invalidate();
    home_grid(&g);
    home_items_build();
    gi = -1;
    for(int i = 0; i < folder_base; i++)
        if(item_page[i] == 0 && item_ai[i] >= 0) { gi = i; break; }
    if(gi < 0) fails++;
    else {
        int ai2 = item_ai[gi];
        int sx2 = g.margin + item_col[gi] * (g.icon + g.gap) + g.icon / 2;
        int sy2 = hpage_first(&g, 0) + item_row[gi] * g.pitch + g.icon / 2;
        int db[4];
        for(int i = 0; i < HOME_DOCK_SLOTS; i++) db[i] = dock_idx[i];
        home_drag_begin(ai2, sx2, sy2);
        home_drag_move(HT_DX(1), dcy);
        if(!home_drag_dock_over || home_drag_dock_slot != 1) fails++;
        if(home_drag_dock_preview[1] != HOME_DOCK_PLACEHOLDER) fails++;
        if(home_drag_dock_swap != -1) fails++;
        home_drag_end(HT_DX(1), dcy);
        /* snapshot [b, c, d, -1], target 1 -> [b, new, c, d] */
        if(dock_idx[0] != db[0] || dock_idx[1] != ai2 ||
           dock_idx[2] != db[1] || dock_idx[3] != db[2]) fails++;
    }

    /* 5. Persistence survives shell_scan_apps() (ids re-resolve). */
    {
        char want[4][32];
        for(int i = 0; i < HOME_DOCK_SLOTS; i++)
            snprintf(want[i], sizeof(want[i]), "%s",
                     dock_idx[i] >= 0 ? apps[dock_idx[i]].id : "");
        shell_scan_apps();
        for(int i = 0; i < HOME_DOCK_SLOTS; i++) {
            const char *got = dock_idx[i] >= 0 ? apps[dock_idx[i]].id : "";
            if(strcmp(want[i], got)) fails++;
        }
    }

    home_drag_clear_state();
    return fails ? 1 : 0;
}
#endif
