/* vqg_gles.c - optional GLES2 rendering backend for VQE (see vqg_gles.h).
 *
 * CPU is the default and the fallback: this file only activates when
 * VQG_BACKEND=gles and EGL/GLES headers exist at build time. On the phone's
 * current kernel there is no Mesa driver for KGSL, so the GLES path is for
 * development on llvmpipe/QEMU (see tools/gpu/README.md).
 */
#include "vqg_gles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(VQG_ENABLE_GLES) && defined(__has_include)
#  if __has_include(<EGL/egl.h>) && __has_include(<GLES2/gl2.h>)
#    define VQG_HAVE_GLES 1
#  endif
#endif
#ifndef VQG_HAVE_GLES
#  define VQG_HAVE_GLES 0
#endif

vqg_backend_t vqg_backend_requested(void)
{
    const char *e = getenv("VQG_BACKEND");
    if (e && (!strcmp(e, "gles") || !strcmp(e, "GLES")))
        return VQG_BACKEND_GLES;
    return VQG_BACKEND_CPU;
}

const char *vqg_backend_name(vqg_backend_t backend)
{
    return backend == VQG_BACKEND_GLES ? "gles" : "cpu";
}

#if VQG_HAVE_GLES

#include <EGL/egl.h>
#include <GLES2/gl2.h>

static EGLDisplay s_dpy;
static EGLSurface s_surf;
static EGLContext s_ctx;
static GLuint s_rect_prog, s_a8_prog;
static GLuint s_quad;
static GLuint s_fbo, s_colour;
static GLuint s_a8_tex;
static int s_w, s_h, s_ready;
static char s_renderer[128] = "none";

static const char *VS =
    "attribute vec2 pos;\n"
    "uniform vec2 u_off;\n"
    "uniform vec2 u_scale;\n"
    "varying vec2 uv;\n"
    "void main() {\n"
    "    uv = pos * 0.5 + 0.5;\n"
    "    gl_Position = vec4(u_off + pos * u_scale, 0.0, 1.0);\n"
    "}\n";

static const char *FS_RECT =
    "precision mediump float;\n"
    "uniform vec4 u_color;\n"
    "void main() { gl_FragColor = u_color; }\n";

static const char *FS_A8 =
    "precision mediump float;\n"
    "varying vec2 uv;\n"
    "uniform vec4 u_color;\n"
    "uniform sampler2D u_tex;\n"
    "void main() {\n"
    "    float a = texture2D(u_tex, uv).r;\n"
    "    gl_FragColor = vec4(u_color.rgb, u_color.a * a);\n"
    "}\n";

static GLuint compile(GLenum type, const char *src)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static GLuint link_program(const char *fs)
{
    GLuint vs = compile(GL_VERTEX_SHADER, VS);
    GLuint f = compile(GL_FRAGMENT_SHADER, fs);
    if (!vs || !f)
        return 0;
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, f);
    glBindAttribLocation(p, 0, "pos");
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    glDeleteShader(vs);
    glDeleteShader(f);
    if (!ok) {
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

int vqg_gles_init(int w, int h)
{
    if (vqg_backend_requested() != VQG_BACKEND_GLES)
        return 0; /* CPU backend: nothing to initialise */
    if (s_ready && w == s_w && h == s_h)
        return 0;
    if (w <= 0 || h <= 0)
        return -1;

    s_dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (s_dpy == EGL_NO_DISPLAY)
        return -1;
    EGLint major = 0, minor = 0;
    if (!eglInitialize(s_dpy, &major, &minor))
        return -1;
    EGLint cfg_attr[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE,
    };
    EGLConfig cfg;
    EGLint n = 0;
    eglChooseConfig(s_dpy, cfg_attr, &cfg, 1, &n);
    if (n < 1)
        return -1;
    EGLint pb[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
    s_surf = eglCreatePbufferSurface(s_dpy, cfg, pb);
    EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    s_ctx = eglCreateContext(s_dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
    if (s_surf == EGL_NO_SURFACE || s_ctx == EGL_NO_CONTEXT ||
        !eglMakeCurrent(s_dpy, s_surf, s_surf, s_ctx))
        return -1;

    s_rect_prog = link_program(FS_RECT);
    s_a8_prog = link_program(FS_A8);
    if (!s_rect_prog || !s_a8_prog)
        return -1;

    static const float quad[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    glGenBuffers(1, &s_quad);
    glBindBuffer(GL_ARRAY_BUFFER, s_quad);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (void *)0);

    glGenTextures(1, &s_a8_tex);
    glBindTexture(GL_TEXTURE_2D, s_a8_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glUniform1i(glGetUniformLocation(s_a8_prog, "u_tex"), 0);

    glGenRenderbuffers(1, &s_colour);
    glBindRenderbuffer(GL_RENDERBUFFER, s_colour);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA4, w, h);
    glGenFramebuffers(1, &s_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, s_fbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                             GL_RENDERBUFFER, s_colour);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        return -1;

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_DEPTH_TEST);
    const char *r = (const char *)glGetString(GL_RENDERER);
    snprintf(s_renderer, sizeof(s_renderer), "%s", r ? r : "?");
    s_w = w;
    s_h = h;
    s_ready = 1;
    return 0;
}

int vqg_gles_ready(void)
{
    return s_ready;
}

const char *vqg_gles_renderer(void)
{
    return s_renderer;
}

void vqg_gles_begin(void)
{
    if (!s_ready)
        return;
    glBindFramebuffer(GL_FRAMEBUFFER, s_fbo);
    glViewport(0, 0, s_w, s_h);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
}

static void set_rect(int x, int y, int w, int h)
{
    float cx = (float)x + (float)w / 2.0f;
    float cy = (float)y + (float)h / 2.0f;
    float ox = cx / (float)s_w * 2.0f - 1.0f;
    float oy = 1.0f - cy / (float)s_h * 2.0f;
    float sx = (float)w / (float)s_w;
    float sy = (float)h / (float)s_h;
    glUniform2f(glGetUniformLocation(s_rect_prog, "u_off"), ox, oy);
    /* The scale uniform is shared by both programs by name. */
    glUniform2f(glGetUniformLocation(s_rect_prog, "u_scale"), sx, sy);
    glUniform2f(glGetUniformLocation(s_a8_prog, "u_off"), ox, oy);
    glUniform2f(glGetUniformLocation(s_a8_prog, "u_scale"), sx, sy);
}

static void colour(uint32_t argb, GLuint prog)
{
    float a = ((argb >> 24) & 0xFF) / 255.0f;
    float r = ((argb >> 16) & 0xFF) / 255.0f;
    float g = ((argb >> 8) & 0xFF) / 255.0f;
    float b = (argb & 0xFF) / 255.0f;
    glUniform4f(glGetUniformLocation(prog, "u_color"), r, g, b, a);
}

void vqg_gles_fill_rect(int x, int y, int w, int h, uint32_t argb)
{
    if (!s_ready || w <= 0 || h <= 0)
        return;
    glUseProgram(s_rect_prog);
    set_rect(x, y, w, h);
    colour(argb, s_rect_prog);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void vqg_gles_draw_a8(int x, int y, int w, int h, const uint8_t *alpha,
                     uint32_t argb)
{
    if (!s_ready || !alpha || w <= 0 || h <= 0)
        return;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s_a8_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, w, h, 0, GL_LUMINANCE,
                 GL_UNSIGNED_BYTE, alpha);
    glUseProgram(s_a8_prog);
    set_rect(x, y, w, h);
    colour(argb, s_a8_prog);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

int vqg_gles_present(uint32_t *dst, int stride)
{
    if (!s_ready || !dst)
        return -1;
    glBindFramebuffer(GL_FRAMEBUFFER, s_fbo);
    uint32_t *pixels = malloc((size_t)s_w * (size_t)s_h * 4);
    if (!pixels)
        return -1;
    glReadPixels(0, 0, s_w, s_h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    for (int y = 0; y < s_h; y++) {
        const uint32_t *src = &pixels[(size_t)(s_h - 1 - y) * s_w];
        uint32_t *row = dst + (size_t)y * stride;
        for (int x = 0; x < s_w; x++) {
            uint32_t p = src[x];
            /* glReadPixels(GL_RGBA) is R,G,B,A in memory: as a little-endian
             * u32 that is 0xAABBGGRR, so swap red and blue for 0xAARRGGBB. */
            uint32_t r = p & 0xFFu;
            uint32_t g = (p >> 8) & 0xFFu;
            uint32_t b = (p >> 16) & 0xFFu;
            row[x] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
    free(pixels);
    return 0;
}

void vqg_gles_shutdown(void)
{
    if (!s_ready)
        return;
    glDeleteFramebuffers(1, &s_fbo);
    glDeleteRenderbuffers(1, &s_colour);
    glDeleteTextures(1, &s_a8_tex);
    glDeleteBuffers(1, &s_quad);
    glDeleteProgram(s_rect_prog);
    glDeleteProgram(s_a8_prog);
    eglMakeCurrent(s_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglTerminate(s_dpy);
    s_ready = 0;
}

#else /* no EGL/GLES headers at build time (e.g. the aarch64 OS build) */

int vqg_gles_init(int w, int h)
{
    (void)w;
    (void)h;
    return vqg_backend_requested() == VQG_BACKEND_GLES ? -1 : 0;
}

int vqg_gles_ready(void) { return 0; }
const char *vqg_gles_renderer(void) { return "cpu (no EGL headers)"; }
void vqg_gles_begin(void) {}
void vqg_gles_fill_rect(int x, int y, int w, int h, uint32_t argb)
{
    (void)x; (void)y; (void)w; (void)h; (void)argb;
}
void vqg_gles_draw_a8(int x, int y, int w, int h, const uint8_t *alpha,
                     uint32_t argb)
{
    (void)x; (void)y; (void)w; (void)h; (void)alpha; (void)argb;
}
int vqg_gles_present(uint32_t *dst, int stride)
{
    (void)dst; (void)stride;
    return -1;
}
void vqg_gles_shutdown(void) {}

#endif
