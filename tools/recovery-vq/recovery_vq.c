/* nova-recovery-vq - recovery GUI for NovaLinux, drawn with VQGraphies.
 *
 * Uses the same VQE engine + QEAF component set as the system shell, so the
 * recovery screen shares the platform's typography, radii and palette
 * instead of inventing a second look. The framebuffer and touch layer is the
 * shared nova-ui one (nv_ui_init / nv_poll / nv_present).
 */
#define _GNU_SOURCE 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/reboot.h>

#include "nova-ui.h"
#include "vqe.h"
#include "qeaf/qeaf.h"
#include "qeaf/qeaf_rs.h"

#define MAX_IMAGES 16
#define FLASH_LOG "/tmp/recovery-flash.log"

struct image {
    char name[128];
    char path[320];
    unsigned long long size;
};

static vqe_display_t *disp;
static vqe_node_t *root;
static uint32_t *shadow;
static int W, H;
static int dirty = 1;

enum { SC_MAIN, SC_IMAGES, SC_CONFIRM, SC_RUN, SC_RESULT, SC_PARTS };
static int screen = SC_MAIN;

static struct image images[MAX_IMAGES];
static int image_n;
static int pending;
static int result_ok;
static char logtext[4096];
static char parts_text[4096];

static void rebuild(void);

static void present(void *user, const vqe_area_t *area, const uint32_t *fb)
{
    (void)user;
    const struct nv_fb *f = nv_fb();
    if(!f || !f->mem || f->bpp != 32 || f->rgb565 || f->w <= 0 || f->h <= 0)
        return;
    if(fb != (const uint32_t *)f->mem) {
        int x1 = area->x1 < 0 ? 0 : area->x1;
        int y1 = area->y1 < 0 ? 0 : area->y1;
        int x2 = area->x2 >= W ? W - 1 : area->x2;
        int y2 = area->y2 >= H ? H - 1 : area->y2;
        if(x1 > x2 || y1 > y2) return;
        size_t row = (size_t)(x2 - x1 + 1) * 4;
        for(int y = y1; y <= y2; y++) {
            uint8_t *dst = f->mem + (size_t)y * (size_t)f->stride +
                           (size_t)x1 * 4;
            const uint32_t *src = fb + (size_t)y * (size_t)W + (size_t)x1;
            memcpy(dst, src, row);
        }
    }
    nv_present();
}

static vqe_node_t *page_new(void)
{
    const qeaf_theme_t *t = qeaf_theme();
    vqe_node_t *page = vqe_node_new(NULL);
    if(!page) return NULL;
    page->style.w = W;
    page->style.h = H;
    page->style.bg = t->canvas;
    page->style.bg_opa = 255;
    page->style.pad_top = page->style.pad_right = 24;
    page->style.pad_bottom = page->style.pad_left = 24;
    vqe_node_set_flow(page, VQE_FLOW_COLUMN, VQE_ALIGN_START,
                      VQE_ALIGN_STRETCH, 12);
    return page;
}

/* ---------- actions ---------- */

static void do_reboot(void)
{
    sync();
    reboot(RB_AUTOBOOT);
}

static void do_poweroff(void)
{
    sync();
    reboot(RB_POWER_OFF);
}

static void on_reboot(void *u) { (void)u; do_reboot(); }
static void on_poweroff(void *u) { (void)u; do_poweroff(); }

static void start_flash(void)
{
    int fd = open(FLASH_LOG, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    pid_t pid = fork();
    if(pid == 0) {
        if(fd >= 0) {
            dup2(fd, 1);
            dup2(fd, 2);
            close(fd);
        }
        execl("/usr/bin/nova-flash", "nova-flash", images[pending].path,
              "boot", "--yes", (char *)NULL);
        _exit(127);
    }
    if(fd >= 0) close(fd);
    int status = 0;
    if(pid > 0) waitpid(pid, &status, 0);
    result_ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    logtext[0] = 0;
    FILE *lf = fopen(FLASH_LOG, "r");
    if(lf) {
        fseek(lf, 0, SEEK_END);
        long len = ftell(lf);
        long start = len > (long)sizeof(logtext) - 1 ? len - (long)sizeof(logtext) + 1 : 0;
        fseek(lf, start, SEEK_SET);
        size_t n = fread(logtext, 1, sizeof(logtext) - 1, lf);
        logtext[n] = 0;
        fclose(lf);
    }
    screen = SC_RESULT;
    dirty = 1;
}

static void scan_images(void)
{
    static const char *dirs[] = { "/opt/state", "/tmp", NULL };
    image_n = 0;
    for(int d = 0; dirs[d] && image_n < MAX_IMAGES; d++) {
        DIR *dp = opendir(dirs[d]);
        if(!dp) continue;
        struct dirent *e;
        while((e = readdir(dp)) && image_n < MAX_IMAGES) {
            size_t n = strlen(e->d_name);
            if(n < 5 || strcmp(e->d_name + n - 4, ".img") != 0) continue;
            struct image *im = &images[image_n];
            snprintf(im->name, sizeof(im->name), "%s", e->d_name);
            snprintf(im->path, sizeof(im->path), "%s/%s", dirs[d], e->d_name);
            struct stat st;
            im->size = stat(im->path, &st) == 0 ? (unsigned long long)st.st_size : 0;
            image_n++;
        }
        closedir(dp);
    }
}

static void load_parts(void)
{
    FILE *f = fopen("/proc/partitions", "r");
    parts_text[0] = 0;
    if(!f) return;
    char line[256];
    size_t used = 0;
    int rows = 0;
    while(fgets(line, sizeof(line), f) && rows < 22) {
        unsigned maj, min, kib;
        char name[64];
        if(sscanf(line, "%u %u %u %63s", &maj, &min, &kib, name) != 4) continue;
        used += (size_t)snprintf(parts_text + used, sizeof(parts_text) - used,
                                 "%s  ·  %u MiB\n", name, kib / 1024);
        if(used >= sizeof(parts_text) - 64) break;
        rows++;
    }
    fclose(f);
}

static void on_images(void *u) { (void)u; scan_images(); screen = SC_IMAGES; dirty = 1; }
static void on_parts(void *u) { (void)u; load_parts(); screen = SC_PARTS; dirty = 1; }
static void on_back(void *u) { (void)u; screen = SC_MAIN; dirty = 1; }
static void on_ok(void *u) { (void)u; screen = SC_MAIN; dirty = 1; }

static void on_image_tap(void *u)
{
    int i = (int)(intptr_t)u;
    if(i < 0 || i >= image_n) return;
    pending = i;
    screen = SC_CONFIRM;
    dirty = 1;
}

static void on_flash_yes(void *u)
{
    (void)u;
    screen = SC_RUN;
    dirty = 1;
    rebuild();
    dirty = 0;
    start_flash();
}

/* ---------- screens ---------- */

static void header(vqe_node_t *page, const char *title, const char *sub)
{
    const qeaf_theme_t *t = qeaf_theme();
    qeaf_navigation_bar_t nav = qeaf_navigation_bar(page, title, NULL);
    if(nav.title) nav.title->style.text_align = VQE_TEXT_LEFT;
    if(sub && sub[0])
        qeaf_rs_label(page, sub, 12, (t->muted.r << 16) | (t->muted.g << 8) | t->muted.b);
}

static void screen_main(vqe_node_t *page)
{
    const qeaf_theme_t *t = qeaf_theme();
    uint32_t ink = ((uint32_t)t->text.r << 16) | ((uint32_t)t->text.g << 8) | t->text.b;
    uint32_t dim = ((uint32_t)t->muted.r << 16) | ((uint32_t)t->muted.g << 8) | t->muted.b;

    header(page, "NovaLinux Recovery", "violet · sm6150 · QEAF native");

    qeaf_card_t c = qeaf_card(page, "Thiết bị");
    qeaf_rs_label(c.body, "Kernel: Linux 4.14 (recovery ramdisk)", 13, ink);
    qeaf_rs_label(c.body, "/dev/mmcblk0p76 boot · p77 recovery", 13, dim);
    qeaf_rs_label(c.body, "Ảnh .img đặt trong /opt/state hoặc /tmp", 12, dim);

    qeaf_button_t b;
    b = qeaf_button(page, "Khởi động lại hệ thống", QEAF_VARIANT_PRIMARY, QEAF_SIZE_MD);
    qeaf_button_on_tap(&b, on_reboot, NULL);
    b = qeaf_button(page, "Nạp ảnh boot (.img)", QEAF_VARIANT_SECONDARY, QEAF_SIZE_MD);
    qeaf_button_on_tap(&b, on_images, NULL);
    b = qeaf_button(page, "Phân vùng bộ nhớ", QEAF_VARIANT_GHOST, QEAF_SIZE_MD);
    qeaf_button_on_tap(&b, on_parts, NULL);
    b = qeaf_button(page, "Tắt nguồn", QEAF_VARIANT_DANGER, QEAF_SIZE_MD);
    qeaf_button_on_tap(&b, on_poweroff, NULL);
}

static void screen_images(vqe_node_t *page)
{
    const qeaf_theme_t *t = qeaf_theme();
    uint32_t dim = ((uint32_t)t->muted.r << 16) | ((uint32_t)t->muted.g << 8) | t->muted.b;

    header(page, "Nạp ảnh boot", "chọn ảnh để ghi vào boot (p76)");
    if(image_n == 0) {
        qeaf_card_t c = qeaf_card(page, "Không tìm thấy ảnh");
        qeaf_rs_label(c.body, "Chép ảnh .img vào /opt/state hoặc /tmp", 13, dim);
    }
    for(int i = 0; i < image_n; i++) {
        char detail[64];
        snprintf(detail, sizeof(detail), "%.1f MiB",
                 (double)images[i].size / (1024.0 * 1024.0));
        qeaf_list_item_t it = qeaf_list_item(page, NULL, images[i].name,
                                             detail, "boot");
        qeaf_list_item_on_tap(&it, on_image_tap, (void *)(intptr_t)i);
    }
    qeaf_button_t b = qeaf_button(page, "Quay lại", QEAF_VARIANT_GHOST, QEAF_SIZE_MD);
    qeaf_button_on_tap(&b, on_back, NULL);
}

static void screen_confirm(vqe_node_t *page)
{
    const qeaf_theme_t *t = qeaf_theme();
    uint32_t ink = ((uint32_t)t->text.r << 16) | ((uint32_t)t->text.g << 8) | t->text.b;

    header(page, "Xác nhận ghi", "thao tác sẽ thay ảnh boot hiện tại");
    qeaf_card_t c = qeaf_card(page, "Ghi vào /dev/mmcblk0p76 (boot)");
    qeaf_rs_label(c.body, images[pending].name, 15, ink);
    qeaf_rs_label(c.body, images[pending].path, 12, 0x8A90A2);
    qeaf_rs_label(c.body, "Ảnh được ghi xong và đọc lại so từng byte", 12, 0x8A90A2);

    qeaf_button_t b = qeaf_button(page, "Ghi ảnh", QEAF_VARIANT_DANGER, QEAF_SIZE_MD);
    qeaf_button_on_tap(&b, on_flash_yes, NULL);
    b = qeaf_button(page, "Huỷ", QEAF_VARIANT_GHOST, QEAF_SIZE_MD);
    qeaf_button_on_tap(&b, on_back, NULL);
}

static void screen_run(vqe_node_t *page)
{
    header(page, "Đang ghi ảnh", "không rút nguồn trong lúc này");
    qeaf_card_t c = qeaf_card(page, images[pending].name);
    qeaf_rs_label(c.body, "nova-flash đang ghi vào p76 và kiểm tra lại…", 13, 0xF2F5FA);
    qeaf_progress_t p = qeaf_progress(page, "Tiến trình", 0, 100, 60,
                                      QEAF_TONE_ACCENT);
    (void)p;
}

static void screen_result(vqe_node_t *page)
{
    header(page, result_ok ? "Đã ghi xong" : "Ghi thất bại",
           result_ok ? "partition đọc lại khớp từng byte"
                     : "kiểm tra nhật ký bên dưới");
    qeaf_card_t c = qeaf_card(page, images[pending].name);
    if(result_ok)
        qeaf_rs_label(c.body, "VERIFIED", 18, 0x35C987);
    else
        qeaf_rs_label(c.body, "FAILED", 18, 0xF06A5E);
    char *p = logtext;
    int lines = 0;
    while(*p && lines < 14) {
        char *nl = strchr(p, '\n');
        char line[256];
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        if(n > sizeof(line) - 1) n = sizeof(line) - 1;
        memcpy(line, p, n);
        line[n] = 0;
        if(line[0])
            qeaf_rs_label(c.body, line, 11, 0x8A90A2);
        lines++;
        if(!nl) break;
        p = nl + 1;
    }
    qeaf_button_t b = qeaf_button(page, "Về menu", QEAF_VARIANT_PRIMARY, QEAF_SIZE_MD);
    qeaf_button_on_tap(&b, on_ok, NULL);
}

static void screen_parts(vqe_node_t *page)
{
    header(page, "Phân vùng", "/proc/partitions");
    qeaf_card_t c = qeaf_card(page, "block devices");
    char *p = parts_text;
    while(*p) {
        char *nl = strchr(p, '\n');
        if(nl) *nl = 0;
        if(*p) qeaf_rs_label(c.body, p, 12, 0xF2F5FA);
        if(!nl) break;
        p = nl + 1;
    }
    qeaf_button_t b = qeaf_button(page, "Quay lại", QEAF_VARIANT_GHOST, QEAF_SIZE_MD);
    qeaf_button_on_tap(&b, on_back, NULL);
}

static void rebuild(void)
{
    if(root) {
        vqe_node_delete(root);
        root = NULL;
    }
    qeaf_forget_all();
    root = page_new();
    if(!root) return;
    switch(screen) {
        case SC_MAIN: screen_main(root); break;
        case SC_IMAGES: screen_images(root); break;
        case SC_CONFIRM: screen_confirm(root); break;
        case SC_RUN: screen_run(root); break;
        case SC_RESULT: screen_result(root); break;
        case SC_PARTS: screen_parts(root); break;
    }
    vqe_display_set_root(disp, root);
    vqe_display_refresh(disp);
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    if(nv_ui_init() < 0) {
        fprintf(stderr, "nova-recovery-vq: display init failed\n");
        return 2;
    }
    W = nv_fb()->w;
    H = nv_fb()->h;
    shadow = (uint32_t *)malloc((size_t)W * (size_t)H * 4);
    if(!shadow) return 3;
    disp = vqe_display_create(W, H, shadow);
    if(!disp) return 4;
    vqe_display_set_flush(disp, present, NULL);
    vqe_display_set_clear(disp, false);

    qeaf_theme_t dark = qeaf_theme_dark();
    qeaf_theme_use(&dark);
    qeaf_font_dir(getenv("NOVA_FONT_DIR") ? getenv("NOVA_FONT_DIR")
                                          : "/usr/share/fonts");
    qeaf_scale(W * 100 / 720);
    qeaf_animations(false);

    scan_images();
    rebuild();

    for(;;) {
        int x = 0, y = 0;
        int ev = nv_poll(&x, &y);
        if(ev == NV_EV_TAP) {
            vqe_input_pointer(disp, x, y, true);
            vqe_input_pointer(disp, x, y, false);
        }
        vqe_tick(16);
        if(dirty) {
            dirty = 0;
            rebuild();
        }
        usleep(8000);
    }
    return 0;
}
