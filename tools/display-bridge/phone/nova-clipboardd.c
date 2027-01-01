/*
 * nova-clipboardd: bridge X11 CLIPBOARD <-> NovaLinux persistent clipboard.
 *
 * Firefox ESR/GTK uses the X11 CLIPBOARD selection for Ctrl+C/Ctrl+V.
 * This daemon mirrors plain UTF-8 text into nova-clipboard.d and serves
 * the latest OS text back through the X11 selection protocol.
 *
 * PRIMARY is deliberately untouched (X11 mouse-selection semantics).
 * Large INCR transfers and non-text MIME payloads are not exported yet.
 */
#define _POSIX_C_SOURCE 200809L
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/extensions/Xfixes.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "nova-clipboard.h"

#define CLIP_CAP (NV_CLIP_TEXT_MAX + 1)

static Display *dpy;
static Window win;
static Atom a_clip, a_targets, a_utf8, a_text, a_plain, a_incr, a_prop, a_time;
static int xfixes_event;
static unsigned long long last_seq;
static int pending_read;
static struct timespec pending_started;

static unsigned long long newest_seq(void)
{
    char path[1024], line[1024];
    const char *base = getenv("NOVA_STATE_DIR");
    snprintf(path, sizeof(path), "%s/clipboard.d/index", base && *base ? base : "/opt/state");
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    unsigned long long seq = 0, v;
    int kind;
    while (fgets(line, sizeof(line), f))
        if (sscanf(line, "%llu\t%d", &v, &kind) == 2 && v > seq) seq = v;
    fclose(f);
    return seq;
}

static int read_latest_text(char *buf, size_t cap)
{
    int kind = nv_clip_kind(0);
    if (kind == NV_CLIP_URI) return nv_clip_text(0, buf, cap);
    if (kind == NV_CLIP_TEXT && nv_clip_latest_text(buf, cap))
        return (int)strlen(buf);
    return -1;
}

static void own_latest(void)
{
    char *buf = malloc(CLIP_CAP);
    if (!buf) return;
    int n = read_latest_text(buf, CLIP_CAP);
    if (n > 0 && buf[0]) {
        XSetSelectionOwner(dpy, a_clip, win, CurrentTime);
        XFlush(dpy);
    } else {
        XSetSelectionOwner(dpy, a_clip, None, CurrentTime);
        XFlush(dpy);
    }
    last_seq = newest_seq();
    free(buf);
}

static void request_external_text(void)
{
    if (pending_read) return;
    XConvertSelection(dpy, a_clip, a_utf8, a_prop, win, CurrentTime);
    XFlush(dpy);
    clock_gettime(CLOCK_MONOTONIC, &pending_started);
    pending_read = 1;
}

static void send_selection(XSelectionRequestEvent *r)
{
    XEvent e;
    memset(&e, 0, sizeof(e));
    e.xselection.type = SelectionNotify;
    e.xselection.display = r->display;
    e.xselection.requestor = r->requestor;
    e.xselection.selection = r->selection;
    e.xselection.target = r->target;
    e.xselection.time = r->time;
    e.xselection.property = None;

    Atom prop = r->property == None ? r->target : r->property;
    if (r->target == a_targets) {
        Atom targets[] = { a_targets, a_utf8, a_text, a_plain, XA_STRING, a_time };
        XChangeProperty(dpy, r->requestor, prop, XA_ATOM, 32, PropModeReplace,
                        (unsigned char *)targets, (int)(sizeof(targets)/sizeof(targets[0])));
        e.xselection.property = prop;
    } else if (r->target == a_time) {
        unsigned long t = (unsigned long)r->time;
        XChangeProperty(dpy, r->requestor, prop, XA_INTEGER, 32, PropModeReplace,
                        (unsigned char *)&t, 1);
        e.xselection.property = prop;
    } else if (r->target == a_utf8 || r->target == a_text ||
               r->target == a_plain || r->target == XA_STRING) {
        char *buf = malloc(CLIP_CAP);
        if (buf) {
            int ok = read_latest_text(buf, CLIP_CAP);
            if (ok > 0 && buf[0]) {
                XChangeProperty(dpy, r->requestor, prop,
                    r->target == XA_STRING ? XA_STRING : a_utf8, 8,
                    PropModeReplace, (unsigned char *)buf, (int)strlen(buf));
                e.xselection.property = prop;
            }
            free(buf);
        }
    }
    XSendEvent(dpy, r->requestor, False, 0, &e);
    XFlush(dpy);
}

static void handle_event(XEvent *ev)
{
    if (ev->type == SelectionRequest) {
        send_selection(&ev->xselectionrequest);
    } else if (ev->type == SelectionClear && ev->xselectionclear.selection == a_clip) {
        /* Another application became owner; XFixes will notify us. */
    } else if (ev->type == SelectionNotify && ev->xselection.selection == a_clip) {
        pending_read = 0;
        if (ev->xselection.property == None) {
            /* Older X11 clients may only expose STRING; don't retry forever. */
            if (ev->xselection.target != XA_STRING) {
                XConvertSelection(dpy, a_clip, XA_STRING, a_prop, win, CurrentTime);
                XFlush(dpy);
                clock_gettime(CLOCK_MONOTONIC, &pending_started);
                pending_read = 1;
            }
            return;
        }
        Atom type = None;
        int format = 0;
        unsigned long nitems = 0, after = 0;
        unsigned char *data = NULL;
        int rc = XGetWindowProperty(dpy, win, a_prop, 0, (CLIP_CAP + 3) / 4,
                    True, AnyPropertyType, &type, &format, &nitems, &after, &data);
        if (rc == Success && data && format == 8 && nitems > 0 &&
            nitems < CLIP_CAP && after == 0) {
            char *text = malloc((size_t)nitems + 1);
            if (text) {
                memcpy(text, data, nitems);
                text[nitems] = 0;
                if (memchr(text, 0, nitems) == NULL)
                    nv_clip_add_text(text);
                free(text);
            }
        }
        if (data) XFree(data);
        last_seq = newest_seq();
        /* Publish the imported text back to all X11 clients. */
        own_latest();
    } else if (ev->type == xfixes_event + XFixesSelectionNotify) {
        XFixesSelectionNotifyEvent *se = (XFixesSelectionNotifyEvent *)ev;
        if (se->selection == a_clip && se->owner != win && se->owner != None)
            request_external_text();
    }
}

int main(void)
{
    int fixes_error = 0;
    dpy = XOpenDisplay(NULL);
    if (!dpy || !XFixesQueryExtension(dpy, &xfixes_event, &fixes_error)) {
        fprintf(stderr, "nova-clipboardd: X11/XFixes unavailable\n");
        return 1;
    }
    int screen = DefaultScreen(dpy);
    win = XCreateSimpleWindow(dpy, RootWindow(dpy, screen), -1, -1, 1, 1, 0, 0, 0);
    a_clip = XInternAtom(dpy, "CLIPBOARD", False);
    a_targets = XInternAtom(dpy, "TARGETS", False);
    a_utf8 = XInternAtom(dpy, "UTF8_STRING", False);
    a_text = XInternAtom(dpy, "TEXT", False);
    a_plain = XInternAtom(dpy, "text/plain;charset=utf-8", False);
    a_incr = XInternAtom(dpy, "INCR", False);
    a_prop = XInternAtom(dpy, "_NOVA_CLIPBOARD_DATA", False);
    a_time = XInternAtom(dpy, "TIMESTAMP", False);
    (void)a_incr;
    XFixesSelectSelectionInput(dpy, win, a_clip,
        XFixesSetSelectionOwnerNotifyMask | XFixesSelectionWindowDestroyNotifyMask |
        XFixesSelectionClientCloseNotifyMask);
    XSelectInput(dpy, win, PropertyChangeMask);
    own_latest();
    fprintf(stderr, "nova-clipboardd: READY display=%s seq=%llu\n",
            DisplayString(dpy), newest_seq());

    while (1) {
        while (XPending(dpy)) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            handle_event(&ev);
        }
        if (pending_read) {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            if (now.tv_sec - pending_started.tv_sec > 2) pending_read = 0;
        }
        unsigned long long seq = newest_seq();
        if (!pending_read && seq && seq != last_seq) own_latest();

        fd_set rfds;
        FD_ZERO(&rfds);
        int fd = ConnectionNumber(dpy);
        FD_SET(fd, &rfds);
        struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };
        int rc = select(fd + 1, &rfds, NULL, NULL, &tv);
        if (rc > 0 && FD_ISSET(fd, &rfds)) XFlush(dpy);
    }
    return 0;
}
