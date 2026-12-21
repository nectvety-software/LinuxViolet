/* host_sdl.c - interactive SDL2 window for the host build of the VQE shell.
 *
 * The shell runs unchanged; this file only replaces the host shim's no-op
 * present/poll/wait with a window, a streaming texture of the 1080x2340
 * framebuffer and mouse/keyboard-to-touch translation. It lets the UI be
 * driven by hand on a desktop (WSLg / X11 / Wayland) instead of rendering a
 * single PPM screenshot.
 *
 * Build with -DNOVA_HOST_SDL and link `sdl2-config --libs`.
 */
#ifdef NOVA_HOST_SDL

#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>

#include "host_shim.h"

static SDL_Window *s_win;
static SDL_Renderer *s_ren;
static SDL_Texture *s_tex;
static int s_state; /* 0 untried, 1 ok, -1 failed */

static int sdl_init(void)
{
    if(s_state) return s_state > 0;
    s_state = -1;
    if(SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 0;
    }
    const struct nv_fb *fb = nv_fb();
    int w = fb && fb->w > 0 ? fb->w / 2 : 540;
    int h = fb && fb->h > 0 ? fb->h / 2 : 1170;
    s_win = SDL_CreateWindow("NovaLinux host", SDL_WINDOWPOS_CENTERED,
                            SDL_WINDOWPOS_CENTERED, w, h,
                            SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if(!s_win) {
        fprintf(stderr, "SDL window: %s\n", SDL_GetError());
        return 0;
    }
    s_ren = SDL_CreateRenderer(s_win, -1, SDL_RENDERER_SOFTWARE);
    if(!s_ren) {
        fprintf(stderr, "SDL renderer: %s\n", SDL_GetError());
        return 0;
    }
    s_tex = SDL_CreateTexture(s_ren, SDL_PIXELFORMAT_ARGB8888,
                             SDL_TEXTUREACCESS_STREAMING,
                             fb ? fb->w : 1080, fb ? fb->h : 2340);
    if(!s_tex) {
        fprintf(stderr, "SDL texture: %s\n", SDL_GetError());
        return 0;
    }
    s_state = 1;
    return 1;
}

void nv_present_sdl(void)
{
    if(!sdl_init()) return;
    const struct nv_fb *fb = nv_fb();
    if(!fb || !fb->mem) return;
    SDL_UpdateTexture(s_tex, NULL, fb->mem, fb->stride);
    SDL_RenderClear(s_ren);
    SDL_RenderCopy(s_ren, s_tex, NULL, NULL);
    SDL_RenderPresent(s_ren);
}

/* Mouse -> touch with a long-press timer, matching the shell's event set:
 * DOWN at press (capture), LONG after 500 ms held still, DRAG while moving,
 * TAP on a short release, DROP on release after a drag. */
int nv_poll_sdl(int *x, int *y)
{
    if(!sdl_init()) return 0;
    /* Headless smoke test: exit after NOVA_SDL_AUTOCLOSE_MS. */
    static Uint32 close_at;
    static int close_init;
    if(!close_init) {
        close_init = 1;
        const char *e = getenv("NOVA_SDL_AUTOCLOSE_MS");
        if(e && *e) close_at = SDL_GetTicks() + (Uint32)atoi(e);
    }
    if(close_at && SDL_GetTicks() >= close_at)
        exit(0);
    static int down, moved, long_sent, x0, y0;
    static Uint32 press_at;
    int out = 0;
    SDL_Event e;
    while(SDL_PollEvent(&e) && !out) {
        switch(e.type) {
        case SDL_QUIT:
            exit(0);
        case SDL_MOUSEBUTTONDOWN:
            if(e.button.button == SDL_BUTTON_LEFT) {
                down = 1;
                moved = long_sent = 0;
                press_at = SDL_GetTicks();
                x0 = e.button.x * 2;
                y0 = e.button.y * 2;
                if(x) *x = x0;
                if(y) *y = y0;
                out = NV_EV_DOWN;
            }
            break;
        case SDL_MOUSEMOTION:
            if(down) {
                int dx = e.motion.x * 2 - x0, dy = e.motion.y * 2 - y0;
                if(dx * dx + dy * dy > 24 * 24) moved = 1;
                if(moved) {
                    if(x) *x = e.motion.x * 2;
                    if(y) *y = e.motion.y * 2;
                    out = NV_EV_DRAG;
                }
            }
            break;
        case SDL_MOUSEBUTTONUP:
            if(e.button.button == SDL_BUTTON_LEFT && down) {
                down = 0;
                if(x) *x = e.button.x * 2;
                if(y) *y = e.button.y * 2;
                out = moved ? NV_EV_DROP : NV_EV_TAP;
            }
            break;
        case SDL_KEYDOWN:
            if(e.key.keysym.sym == SDLK_ESCAPE)
                exit(0);
            if(x) *x = (int)e.key.keysym.sym;
            if(y) *y = 0;
            out = NV_EV_KEY;
            break;
        case SDL_KEYUP:
            if(x) *x = (int)e.key.keysym.sym;
            if(y) *y = 0;
            out = NV_EV_KEYUP;
            break;
        default:
            break;
        }
    }
    if(!out && down && !moved && !long_sent &&
       SDL_GetTicks() - press_at >= 500) {
        long_sent = 1;
        if(x) *x = x0;
        if(y) *y = y0;
        out = NV_EV_LONG;
    }
    return out;
}

void nv_wait_sdl(int ms)
{
    SDL_Delay((Uint32)(ms > 0 ? ms : 0));
}

#endif /* NOVA_HOST_SDL */
