/* vqg_gles.c - optional GLES2 rendering backend for VQE / Nova UI.
 *
 * CPU is the default and the fallback: this file only activates when
 * VQG_BACKEND=gles and EGL/GLES headers exist at build time. On violet the
 * EGL/GLES stack is Mesa Zink -> Khronos Vulkan loader -> Turnip KGSL.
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

#define VQG_TEX_CACHE 128

typedef struct {
    void *key;
    int w, h, kind;
    GLuint tex;
    uint32_t tick;
} tex_entry_t;

typedef struct {
    GLuint id;
    GLint u_rect, u_screen, u_radius, u_border;
    GLint u_color1, u_color2, u_gradient;
    GLint u_clip, u_clip_radius, u_opa;
    GLint u_tex, u_tint, u_is_mask, u_shear;
    GLint u_p1, u_p2, u_width, u_center, u_a0, u_a1;
} prog_t;

static EGLDisplay s_dpy = EGL_NO_DISPLAY;
static EGLSurface s_surf = EGL_NO_SURFACE;
static EGLContext s_ctx = EGL_NO_CONTEXT;
static prog_t s_shape, s_tex, s_line, s_arc;
static GLuint s_quad;
static GLuint s_fbo, s_color, s_frame_tex;
static unsigned char *s_frame_buf;
static int s_frame_buf_n;
static int s_w, s_h, s_ready;
static char s_renderer[160] = "none";

static float s_clip[4] = { 0, 0, 0, 0 };
static float s_clip_radius = 0.0f;
static float s_opa = 1.0f;

static tex_entry_t s_cache[VQG_TEX_CACHE];
static uint32_t s_tick;

static const char *VS =
    "attribute vec2 a_pos;\n"
    "uniform vec4 u_rect;\n"
    "uniform vec2 u_screen;\n"
    "varying vec2 v_px;\n"
    "void main() {\n"
    "    vec2 p = u_rect.xy + a_pos * u_rect.zw;\n"
    "    v_px = p;\n"
    "    gl_Position = vec4(p.x / u_screen.x * 2.0 - 1.0,\n"
    "                       1.0 - p.y / u_screen.y * 2.0, 0.0, 1.0);\n"
    "}\n";

/* Rounded rectangle / ring / gradient / rounded clip. */
static const char *FS_SHAPE =
    "precision highp float;\n"
    "varying vec2 v_px;\n"
    "uniform vec4 u_rect;\n"
    "uniform float u_radius;\n"
    "uniform float u_border;\n"
    "uniform vec4 u_color1;\n"
    "uniform vec4 u_color2;\n"
    "uniform float u_gradient;\n"
    "uniform vec4 u_clip;\n"
    "uniform float u_clip_radius;\n"
    "uniform float u_opa;\n"
    "float sd_rrect(vec2 p, vec4 r, float rad) {\n"
    "    vec2 c = r.xy + r.zw * 0.5;\n"
    "    vec2 h = r.zw * 0.5;\n"
    "    rad = min(rad, min(h.x, h.y));\n"
    "    vec2 d = abs(p - c) - h + vec2(rad);\n"
    "    return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - rad;\n"
    "}\n"
    "float cov(vec4 r, float rad) {\n"
    "    if (r.z <= 0.0 || r.w <= 0.0) return 0.0;\n"
    "    return clamp(0.5 - sd_rrect(v_px, r, rad), 0.0, 1.0);\n"
    "}\n"
    "void main() {\n"
    "    float a = cov(u_rect, u_radius);\n"
    "    if (u_border > 0.0) {\n"
    "        vec4 ir = vec4(u_rect.x + u_border, u_rect.y + u_border,\n"
    "                       u_rect.z - 2.0 * u_border,\n"
    "                       u_rect.w - 2.0 * u_border);\n"
    "        float inner = (ir.z > 0.0 && ir.w > 0.0)\n"
    "                    ? cov(ir, max(u_radius - u_border, 0.0)) : 0.0;\n"
    "        a = max(a - inner, 0.0);\n"
    "    }\n"
    "    a *= cov(u_clip, u_clip_radius);\n"
    "    if (a <= 0.0) discard;\n"
    "    float t = clamp((v_px.y - u_rect.y) / max(u_rect.w, 1.0),\n"
    "                    0.0, 1.0);\n"
    "    vec4 col = mix(u_color1, u_color2, t * u_gradient);\n"
    "    gl_FragColor = vec4(col.rgb, col.a * a * u_opa);\n"
    "}\n";

/* A8 alpha mask (glyph/icon) or RGBA image, tinted, with clip + shear. */
static const char *FS_TEX =
    "precision highp float;\n"
    "varying vec2 v_px;\n"
    "uniform vec4 u_rect;\n"
    "uniform vec4 u_clip;\n"
    "uniform float u_clip_radius;\n"
    "uniform float u_opa;\n"
    "uniform vec4 u_tint;\n"
    "uniform float u_is_mask;\n"
    "uniform float u_shear;\n"
    "uniform sampler2D u_tex;\n"
    "float sd_rrect(vec2 p, vec4 r, float rad) {\n"
    "    vec2 c = r.xy + r.zw * 0.5;\n"
    "    vec2 h = r.zw * 0.5;\n"
    "    rad = min(rad, min(h.x, h.y));\n"
    "    vec2 d = abs(p - c) - h + vec2(rad);\n"
    "    return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - rad;\n"
    "}\n"
    "float clip_cov() {\n"
    "    if (u_clip.z <= 0.0 || u_clip.w <= 0.0) return 0.0;\n"
    "    return clamp(0.5 - sd_rrect(v_px, u_clip, u_clip_radius),\n"
    "                 0.0, 1.0);\n"
    "}\n"
    "void main() {\n"
    "    float cc = clip_cov();\n"
    "    if (cc <= 0.0) discard;\n"
    "    vec2 local = v_px - u_rect.xy;\n"
    "    float sx = 0.0;\n"
    "    if (u_shear != 0.0) {\n"
    "        float row = clamp(local.y - 0.5, 0.0, max(u_rect.w - 1.0, 0.0));\n"
    "        sx = (u_rect.w - 1.0 - row) * u_shear / max(u_rect.w - 1.0, 1.0);\n"
    "    }\n"
    "    vec2 uv = vec2((local.x - sx) / u_rect.z, local.y / u_rect.w);\n"
    "    vec4 t = texture2D(u_tex, uv);\n"
    "    float a;\n"
    "    vec3 rgb;\n"
    "    if (u_is_mask > 0.5) {\n"
    "        a = t.r;\n"
    "        rgb = u_tint.rgb;\n"
    "    } else {\n"
    "        a = t.a;\n"
    "        rgb = t.rgb * u_tint.rgb;\n"
    "    }\n"
    "    a *= u_tint.a * cc * u_opa;\n"
    "    if (a <= 0.0) discard;\n"
    "    gl_FragColor = vec4(rgb, a);\n"
    "}\n";

static const char *FS_LINE =
    "precision highp float;\n"
    "varying vec2 v_px;\n"
    "uniform vec4 u_color1;\n"
    "uniform vec4 u_clip;\n"
    "uniform float u_clip_radius;\n"
    "uniform float u_opa;\n"
    "uniform vec2 u_p1;\n"
    "uniform vec2 u_p2;\n"
    "uniform float u_width;\n"
    "float sd_rrect(vec2 p, vec4 r, float rad) {\n"
    "    vec2 c = r.xy + r.zw * 0.5;\n"
    "    vec2 h = r.zw * 0.5;\n"
    "    rad = min(rad, min(h.x, h.y));\n"
    "    vec2 d = abs(p - c) - h + vec2(rad);\n"
    "    return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - rad;\n"
    "}\n"
    "void main() {\n"
    "    float cc = 0.0;\n"
    "    if (u_clip.z > 0.0 && u_clip.w > 0.0)\n"
    "        cc = clamp(0.5 - sd_rrect(v_px, u_clip, u_clip_radius),\n"
    "                   0.0, 1.0);\n"
    "    if (cc <= 0.0) discard;\n"
    "    vec2 pa = v_px - u_p1;\n"
    "    vec2 ba = u_p2 - u_p1;\n"
    "    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);\n"
    "    float d = length(pa - ba * h) - u_width * 0.5;\n"
    "    float a = clamp(0.5 - d, 0.0, 1.0) * cc * u_opa * u_color1.a;\n"
    "    if (a <= 0.0) discard;\n"
    "    gl_FragColor = vec4(u_color1.rgb, a);\n"
    "}\n";

static const char *FS_ARC =
    "precision highp float;\n"
    "varying vec2 v_px;\n"
    "uniform vec4 u_color1;\n"
    "uniform vec4 u_clip;\n"
    "uniform float u_clip_radius;\n"
    "uniform float u_opa;\n"
    "uniform vec2 u_center;\n"
    "uniform float u_radius;\n"
    "uniform float u_width;\n"
    "uniform float u_a0;\n"
    "uniform float u_a1;\n"
    "float sd_rrect(vec2 p, vec4 r, float rad) {\n"
    "    vec2 c = r.xy + r.zw * 0.5;\n"
    "    vec2 h = r.zw * 0.5;\n"
    "    rad = min(rad, min(h.x, h.y));\n"
    "    vec2 d = abs(p - c) - h + vec2(rad);\n"
    "    return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - rad;\n"
    "}\n"
    "float sd_cap(vec2 p, float ang) {\n"
    "    vec2 c = u_center + u_radius * vec2(cos(ang), sin(ang));\n"
    "    return length(p - c) - u_width * 0.5;\n"
    "}\n"
    "void main() {\n"
    "    float cc = 0.0;\n"
    "    if (u_clip.z > 0.0 && u_clip.w > 0.0)\n"
    "        cc = clamp(0.5 - sd_rrect(v_px, u_clip, u_clip_radius),\n"
    "                   0.0, 1.0);\n"
    "    if (cc <= 0.0) discard;\n"
    "    vec2 p = v_px - u_center;\n"
    "    float dist = length(p);\n"
    "    float d = abs(dist - u_radius) - u_width * 0.5;\n"
    "    float span = u_a1 - u_a0;\n"
    "    if (span < 360.0) {\n"
    "        float ang = atan(p.y, p.x);\n"
    "        float delta = mod(degrees(ang) - u_a0 + 720.0, 360.0);\n"
    "        if (delta > span) {\n"
    "            d = min(sd_cap(v_px, radians(u_a0)),\n"
    "                    sd_cap(v_px, radians(u_a1)));\n"
    "        } else {\n"
    "            float da = min(delta, span - delta);\n"
    "            float cap_d = min(sd_cap(v_px, radians(u_a0)),\n"
    "                              sd_cap(v_px, radians(u_a1)));\n"
    "            if (da < 0.0) d = cap_d;\n"
    "        }\n"
    "    }\n"
    "    float a = clamp(0.5 - d, 0.0, 1.0) * cc * u_opa * u_color1.a;\n"
    "    if (a <= 0.0) discard;\n"
    "    gl_FragColor = vec4(u_color1.rgb, a);\n"
    "}\n";

static char *read_shader(GLenum type, const char *src, const char *name)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        GLsizei n = 0;
        glGetShaderInfoLog(s, sizeof(log), &n, log);
        fprintf(stderr, "vqg_gles: %s shader: %.*s\n", name, (int)n, log);
        glDeleteShader(s);
        return NULL;
    }
    return (char *)(long)s; /* opaque handle carried through prog build */
}

static int build_prog(prog_t *p, const char *fs, const char *name, int is_shape)
{
    memset(p, 0, sizeof(*p));
    GLuint vs = (GLuint)(long)read_shader(GL_VERTEX_SHADER, VS, name);
    GLuint f = (GLuint)(long)read_shader(GL_FRAGMENT_SHADER, fs, name);
    if (!vs || !f) {
        if (vs) glDeleteShader(vs);
        if (f) glDeleteShader(f);
        return -1;
    }
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, f);
    glBindAttribLocation(prog, 0, "a_pos");
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        GLsizei n = 0;
        glGetProgramInfoLog(prog, sizeof(log), &n, log);
        fprintf(stderr, "vqg_gles: link %s: %.*s\n", name, (int)n, log);
        glDeleteProgram(prog);
        return -1;
    }
    p->id = prog;
    p->u_rect = glGetUniformLocation(prog, "u_rect");
    p->u_screen = glGetUniformLocation(prog, "u_screen");
    p->u_radius = glGetUniformLocation(prog, "u_radius");
    p->u_border = glGetUniformLocation(prog, "u_border");
    p->u_color1 = glGetUniformLocation(prog, "u_color1");
    p->u_color2 = glGetUniformLocation(prog, "u_color2");
    p->u_gradient = glGetUniformLocation(prog, "u_gradient");
    p->u_tex = glGetUniformLocation(prog, "u_tex");
    p->u_tint = glGetUniformLocation(prog, "u_tint");
    p->u_is_mask = glGetUniformLocation(prog, "u_is_mask");
    p->u_shear = glGetUniformLocation(prog, "u_shear");
    p->u_clip = glGetUniformLocation(prog, "u_clip");
    p->u_clip_radius = glGetUniformLocation(prog, "u_clip_radius");
    p->u_opa = glGetUniformLocation(prog, "u_opa");
    p->u_p1 = glGetUniformLocation(prog, "u_p1");
    p->u_p2 = glGetUniformLocation(prog, "u_p2");
    p->u_width = glGetUniformLocation(prog, "u_width");
    p->u_center = glGetUniformLocation(prog, "u_center");
    p->u_a0 = glGetUniformLocation(prog, "u_a0");
    p->u_a1 = glGetUniformLocation(prog, "u_a1");
    (void)is_shape;
    return 0;
}

static void drop_fbo(void)
{
    if (s_color) { glDeleteTextures(1, &s_color); s_color = 0; }
    if (s_fbo) { glDeleteFramebuffers(1, &s_fbo); s_fbo = 0; }
}

static void drop_progs(void)
{
    if (s_shape.id) { glDeleteProgram(s_shape.id); memset(&s_shape, 0, sizeof(s_shape)); }
    if (s_tex.id) { glDeleteProgram(s_tex.id); memset(&s_tex, 0, sizeof(s_tex)); }
    if (s_line.id) { glDeleteProgram(s_line.id); memset(&s_line, 0, sizeof(s_line)); }
    if (s_arc.id) { glDeleteProgram(s_arc.id); memset(&s_arc, 0, sizeof(s_arc)); }
}

static void drop_cache(void)
{
    for (int i = 0; i < VQG_TEX_CACHE; i++) {
        if (s_cache[i].tex) {
            glDeleteTextures(1, &s_cache[i].tex);
            s_cache[i].tex = 0;
        }
        s_cache[i].key = NULL;
    }
}

static int make_fbo(int w, int h)
{
    s_color = 0;
    s_fbo = 0;
    glGenTextures(1, &s_color);
    glBindTexture(GL_TEXTURE_2D, s_color);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, NULL);
    glGenFramebuffers(1, &s_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, s_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, s_color, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "vqg_gles: incomplete FBO\n");
        drop_fbo();
        return -1;
    }
    return 0;
}

static void set_default_state(void)
{
    s_clip[0] = 0.0f;
    s_clip[1] = 0.0f;
    s_clip[2] = (float)s_w;
    s_clip[3] = (float)s_h;
    s_clip_radius = 0.0f;
    s_opa = 1.0f;
}

int vqg_gles_init(int w, int h)
{
    if (vqg_backend_requested() != VQG_BACKEND_GLES)
        return 0; /* CPU backend: nothing to initialise */
    if (s_ready && w == s_w && h == s_h)
        return 0;
    if (s_ready)
        vqg_gles_shutdown();
    if (w <= 0 || h <= 0)
        return -1;

    s_dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (s_dpy == EGL_NO_DISPLAY)
        return -1;
    EGLint major = 0, minor = 0;
    if (!eglInitialize(s_dpy, &major, &minor)) {
        s_dpy = EGL_NO_DISPLAY;
        return -1;
    }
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
        goto fail;
    EGLint pb[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
    s_surf = eglCreatePbufferSurface(s_dpy, cfg, pb);
    EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    s_ctx = eglCreateContext(s_dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
    if (s_surf == EGL_NO_SURFACE || s_ctx == EGL_NO_CONTEXT ||
        !eglMakeCurrent(s_dpy, s_surf, s_surf, s_ctx))
        goto fail;

    if (build_prog(&s_shape, FS_SHAPE, "shape", 1) != 0 ||
        build_prog(&s_tex, FS_TEX, "tex", 0) != 0 ||
        build_prog(&s_line, FS_LINE, "line", 0) != 0 ||
        build_prog(&s_arc, FS_ARC, "arc", 0) != 0)
        goto fail;

    static const float quad[] = { 0, 0, 1, 0, 0, 1, 1, 1 };
    glGenBuffers(1, &s_quad);
    glBindBuffer(GL_ARRAY_BUFFER, s_quad);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);

    if (make_fbo(w, h) != 0)
        goto fail;

    memset(s_cache, 0, sizeof(s_cache));
    s_tick = 0;
    s_w = w;
    s_h = h;
    set_default_state();

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    const char *r = (const char *)glGetString(GL_RENDERER);
    snprintf(s_renderer, sizeof(s_renderer), "%s", r ? r : "?");
    s_ready = 1;
    return 0;

fail:
    drop_progs();
    drop_fbo();
    if (s_dpy != EGL_NO_DISPLAY) {
        if (s_ctx != EGL_NO_CONTEXT)
            eglMakeCurrent(s_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE,
                           EGL_NO_CONTEXT);
        if (s_surf != EGL_NO_SURFACE) eglDestroySurface(s_dpy, s_surf);
        if (s_ctx != EGL_NO_CONTEXT) eglDestroyContext(s_dpy, s_ctx);
        eglTerminate(s_dpy);
    }
    s_dpy = EGL_NO_DISPLAY;
    s_surf = EGL_NO_SURFACE;
    s_ctx = EGL_NO_CONTEXT;
    return -1;
}

int vqg_gles_ready(void)
{
    return s_ready;
}

const char *vqg_gles_renderer(void)
{
    return s_renderer;
}

void vqg_gles_set_state(int x1, int y1, int x2, int y2,
                        int clip_radius, int opa)
{
    if (!s_ready)
        return;
    if (x2 < x1 || y2 < y1) {
        s_clip[2] = 0.0f;
        s_clip[3] = 0.0f;
    } else {
        s_clip[0] = (float)x1;
        s_clip[1] = (float)y1;
        s_clip[2] = (float)(x2 - x1 + 1);
        s_clip[3] = (float)(y2 - y1 + 1);
    }
    s_clip_radius = (float)(clip_radius > 0 ? clip_radius : 0);
    if (opa < 0) opa = 0;
    if (opa > 255) opa = 255;
    s_opa = (float)opa / 255.0f;
}

void vqg_gles_begin(void)
{
    if (!s_ready)
        return;
    glBindFramebuffer(GL_FRAMEBUFFER, s_fbo);
    glViewport(0, 0, s_w, s_h);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    set_default_state();
}

static void bind_quad(void)
{
    glBindBuffer(GL_ARRAY_BUFFER, s_quad);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (void *)0);
}

static void common_rect(prog_t *p, float x, float y, float w, float h)
{
    glUseProgram(p->id);
    glUniform4f(p->u_rect, x, y, w, h);
    glUniform2f(p->u_screen, (float)s_w, (float)s_h);
    glUniform4f(p->u_clip, s_clip[0], s_clip[1], s_clip[2], s_clip[3]);
    glUniform1f(p->u_clip_radius, s_clip_radius);
    glUniform1f(p->u_opa, s_opa);
}

static void col4(uint32_t argb, float opa, float out[4])
{
    out[0] = (float)((argb >> 16) & 0xFF) / 255.0f;
    out[1] = (float)((argb >> 8) & 0xFF) / 255.0f;
    out[2] = (float)(argb & 0xFF) / 255.0f;
    out[3] = (float)((argb >> 24) & 0xFF) / 255.0f * opa;
}

static void draw_shape(float x, float y, float w, float h, float radius,
                       float border, uint32_t c1, uint32_t c2, int gradient,
                       float opa)
{
    if (!s_ready || w <= 0.0f || h <= 0.0f || s_opa <= 0.0f)
        return;
    if (s_clip[2] <= 0.0f || s_clip[3] <= 0.0f)
        return;
    common_rect(&s_shape, x, y, w, h);
    float o = (opa < 0.0f ? 0.0f : (opa > 1.0f ? 1.0f : opa));
    float a[4], b[4];
    col4(c1, o, a);
    col4(gradient ? c2 : c1, o, b);
    glUniform1f(s_shape.u_radius, radius);
    glUniform1f(s_shape.u_border, border);
    glUniform4fv(s_shape.u_color1, 1, a);
    glUniform4fv(s_shape.u_color2, 1, b);
    glUniform1f(s_shape.u_gradient, gradient ? 1.0f : 0.0f);
    bind_quad();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void vqg_gles_fill_rect(int x, int y, int w, int h, uint32_t argb)
{
    draw_shape((float)x, (float)y, (float)w, (float)h, 0.0f, 0.0f,
               argb, argb, 0, 1.0f);
}

void vqg_gles_fill_rounded(int x, int y, int w, int h, int radius,
                           uint32_t argb, int opa)
{
    if (opa < 0) opa = 0;
    if (opa > 255) opa = 255;
    draw_shape((float)x, (float)y, (float)w, (float)h,
               (float)(radius > 0 ? radius : 0), 0.0f, argb, argb, 0,
               (float)opa / 255.0f);
}

void vqg_gles_fill_grad(int x, int y, int w, int h, int radius,
                        uint32_t top, uint32_t bottom, int opa)
{
    if (opa < 0) opa = 0;
    if (opa > 255) opa = 255;
    draw_shape((float)x, (float)y, (float)w, (float)h,
               (float)(radius > 0 ? radius : 0), 0.0f, top, bottom, 1,
               (float)opa / 255.0f);
}

void vqg_gles_draw_border(int x, int y, int w, int h, int radius, int width,
                          uint32_t argb, int opa)
{
    if (width <= 0)
        return;
    if (opa < 0) opa = 0;
    if (opa > 255) opa = 255;
    draw_shape((float)x, (float)y, (float)w, (float)h,
               (float)(radius > 0 ? radius : 0), (float)width, argb, argb, 0,
               (float)opa / 255.0f);
}

void vqg_gles_fill_circle(int cx, int cy, int r, uint32_t argb, int opa)
{
    if (r <= 0)
        return;
    if (opa < 0) opa = 0;
    if (opa > 255) opa = 255;
    /* CPU circle uses continuous centre (cx, cy) and radius r. */
    draw_shape((float)(cx - r), (float)(cy - r), (float)(2 * r),
               (float)(2 * r), (float)r, 0.0f, argb, argb, 0,
               (float)opa / 255.0f);
}

static GLuint upload_tex(int w, int h, const void *data, int kind)
{
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (kind == 0 || kind == 1) {
        unsigned char *tmp = NULL;
        const void *src = data;
        if (kind == 1) {
            const uint16_t *mask = (const uint16_t *)data;
            tmp = (unsigned char *)malloc((size_t)w * (size_t)h);
            if (!tmp) {
                glDeleteTextures(1, &tex);
                return 0;
            }
            for (int i = 0; i < w * h; i++)
                tmp[i] = (mask[i] == 0xFFFF) ? 0 : 255;
            src = tmp;
        }
        glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, w, h, 0, GL_LUMINANCE,
                     GL_UNSIGNED_BYTE, src);
        free(tmp);
    } else {
        const uint32_t *px = (const uint32_t *)data;
        unsigned char *tmp = (unsigned char *)malloc((size_t)w * (size_t)h * 4);
        if (!tmp) {
            glDeleteTextures(1, &tex);
            return 0;
        }
        for (int i = 0; i < w * h; i++) {
            uint32_t p = px[i];
            tmp[i * 4 + 0] = (unsigned char)((p >> 16) & 0xFF);
            tmp[i * 4 + 1] = (unsigned char)((p >> 8) & 0xFF);
            tmp[i * 4 + 2] = (unsigned char)(p & 0xFF);
            tmp[i * 4 + 3] = (kind == 3) ? 255 : (unsigned char)(p >> 24);
        }
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, tmp);
        free(tmp);
    }
    return tex;
}

static GLuint get_tex(const void *key, int w, int h, int kind)
{
    if (!key || w <= 0 || h <= 0)
        return 0;
    int empty = -1, oldest = 0;
    for (int i = 0; i < VQG_TEX_CACHE; i++) {
        tex_entry_t *e = &s_cache[i];
        if (e->tex && e->key == key && e->w == w && e->h == h &&
            e->kind == kind) {
            e->tick = ++s_tick;
            return e->tex;
        }
        if (!e->tex && empty < 0)
            empty = i;
        if (e->tex && e->tick < s_cache[oldest].tick)
            oldest = i;
    }
    int idx = empty >= 0 ? empty : oldest;
    tex_entry_t *e = &s_cache[idx];
    if (e->tex)
        glDeleteTextures(1, &e->tex);
    e->tex = upload_tex(w, h, key, kind);
    e->key = (void *)key;
    e->w = w;
    e->h = h;
    e->kind = kind;
    e->tick = ++s_tick;
    return e->tex;
}

static void draw_tex(int x, int y, int w, int h, const void *pixels,
                     int sw, int sh, int kind, uint32_t tint, float shear)
{
    if (!s_ready || w <= 0 || h <= 0 || s_opa <= 0.0f)
        return;
    if (s_clip[2] <= 0.0f || s_clip[3] <= 0.0f)
        return;
    GLuint tex = get_tex(pixels, sw, sh, kind);
    if (!tex)
        return;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    common_rect(&s_tex, (float)x, (float)y, (float)w, (float)h);
    float tint4[4];
    col4(tint, 1.0f, tint4);
    tint4[3] = (float)((tint >> 24) & 0xFF) / 255.0f;
    glUniform4fv(s_tex.u_tint, 1, tint4);
    glUniform1f(s_tex.u_is_mask, (kind == 0 || kind == 1) ? 1.0f : 0.0f);
    glUniform1f(s_tex.u_shear, shear);
    glUniform1i(s_tex.u_tex, 0);
    bind_quad();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void vqg_gles_draw_a8(int x, int y, int w, int h, const uint8_t *alpha,
                     uint32_t argb)
{
    if (!alpha)
        return;
    draw_tex(x, y, w, h, alpha, w, h, 0, argb, 0.0f);
}

void vqg_gles_draw_a8_shear(int x, int y, int w, int h,
                            const uint8_t *alpha, uint32_t argb, int shear)
{
    if (!alpha)
        return;
    draw_tex(x, y, w, h, alpha, w, h, 0, argb, (float)shear);
}

void vqg_gles_draw_line(int x1, int y1, int x2, int y2, int width,
                        uint32_t argb, int opa)
{
    if (!s_ready || width <= 0 || s_opa <= 0.0f)
        return;
    if (s_clip[2] <= 0.0f || s_clip[3] <= 0.0f)
        return;
    float pad = (float)width * 0.5f + 2.0f;
    float lx = (float)(x1 < x2 ? x1 : x2) - pad;
    float ty = (float)(y1 < y2 ? y1 : y2) - pad;
    float rxx = (float)(x1 > x2 ? x1 : x2) + pad;
    float by = (float)(y1 > y2 ? y1 : y2) + pad;
    if (opa < 0) opa = 0;
    if (opa > 255) opa = 255;
    common_rect(&s_line, lx, ty, rxx - lx, by - ty);
    float c4[4];
    col4(argb, (float)opa / 255.0f, c4);
    glUniform4fv(s_line.u_color1, 1, c4);
    glUniform2f(s_line.u_p1, (float)x1, (float)y1);
    glUniform2f(s_line.u_p2, (float)x2, (float)y2);
    glUniform1f(s_line.u_width, (float)width);
    bind_quad();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void vqg_gles_draw_arc(int cx, int cy, int r, int start_deg, int end_deg,
                       int width, uint32_t argb, int opa)
{
    if (!s_ready || r <= 0 || width <= 0 || end_deg <= start_deg ||
        s_opa <= 0.0f)
        return;
    if (s_clip[2] <= 0.0f || s_clip[3] <= 0.0f)
        return;
    float ext = (float)r + (float)width * 0.5f + 2.0f;
    float lx = (float)cx - ext, ty = (float)cy - ext;
    if (opa < 0) opa = 0;
    if (opa > 255) opa = 255;
    common_rect(&s_arc, lx, ty, 2.0f * ext, 2.0f * ext);
    float c4[4];
    col4(argb, (float)opa / 255.0f, c4);
    glUniform4fv(s_arc.u_color1, 1, c4);
    glUniform2f(s_arc.u_center, (float)cx, (float)cy);
    glUniform1f(s_arc.u_radius, (float)r);
    glUniform1f(s_arc.u_width, (float)width);
    glUniform1f(s_arc.u_a0, (float)start_deg);
    glUniform1f(s_arc.u_a1, (float)end_deg);
    bind_quad();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void vqg_gles_draw_image(int x, int y, int w, int h, const void *pixels,
                         int sw, int sh, int mode, uint32_t tint)
{
    if (!pixels)
        return;
    int kind = mode == 1 ? 1 : (mode == 2 ? 2 : 3);
    draw_tex(x, y, w, h, pixels, sw, sh, kind, tint, 0.0f);
}

int vqg_gles_blit_frame(uint32_t *fb, int w, int h, int stride)
{
    if (!fb || w <= 0 || h <= 0 || stride < w)
        return -1;
    if (vqg_backend_requested() != VQG_BACKEND_GLES)
        return -1;
    if (vqg_gles_init(w, h) != 0 || !s_ready)
        return -1;
    int need = w * h * 4;
    if (s_frame_buf_n < need) {
        unsigned char *nb = (unsigned char *)realloc(s_frame_buf, (size_t)need);
        if (!nb)
            return -1;
        s_frame_buf = nb;
        s_frame_buf_n = need;
    }
    for (int y = 0; y < h; y++) {
        const uint32_t *src = fb + (size_t)y * (size_t)stride;
        unsigned char *dst = s_frame_buf + (size_t)y * (size_t)w * 4;
        for (int x = 0; x < w; x++) {
            uint32_t p = src[x];
            dst[x * 4 + 0] = (unsigned char)((p >> 16) & 0xFF);
            dst[x * 4 + 1] = (unsigned char)((p >> 8) & 0xFF);
            dst[x * 4 + 2] = (unsigned char)(p & 0xFF);
            dst[x * 4 + 3] = 255;
        }
    }
    if (!s_frame_tex) {
        glGenTextures(1, &s_frame_tex);
        glBindTexture(GL_TEXTURE_2D, s_frame_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    vqg_gles_begin();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s_frame_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, s_frame_buf);
    common_rect(&s_tex, 0.0f, 0.0f, (float)w, (float)h);
    glUniform4f(s_tex.u_tint, 1.0f, 1.0f, 1.0f, 1.0f);
    glUniform1f(s_tex.u_is_mask, 0.0f);
    glUniform1f(s_tex.u_shear, 0.0f);
    glUniform1i(s_tex.u_tex, 0);
    bind_quad();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    return vqg_gles_present(fb, stride);
}

int vqg_gles_present(uint32_t *dst, int stride)
{
    if (!s_ready || !dst)
        return -1;
    uint32_t *pixels = (uint32_t *)malloc((size_t)s_w * (size_t)s_h * 4);
    if (!pixels)
        return -1;
    glBindFramebuffer(GL_FRAMEBUFFER, s_fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, s_w, s_h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    for (int y = 0; y < s_h; y++) {
        const unsigned char *src =
            (const unsigned char *)&pixels[(size_t)(s_h - 1 - y) * s_w];
        uint32_t *row = dst + (size_t)y * (size_t)stride;
        for (int x = 0; x < s_w; x++) {
            const unsigned char *p = src + (size_t)x * 4;
            row[x] = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) |
                     (uint32_t)p[2];
        }
    }
    free(pixels);
    return 0;
}

void vqg_gles_shutdown(void)
{
    if (!s_ready && s_dpy == EGL_NO_DISPLAY)
        return;
    if (s_ready) {
        drop_cache();
        if (s_frame_tex) { glDeleteTextures(1, &s_frame_tex); s_frame_tex = 0; }
        if (s_frame_buf) { free(s_frame_buf); s_frame_buf = NULL; s_frame_buf_n = 0; }
        if (s_quad) { glDeleteBuffers(1, &s_quad); s_quad = 0; }
        drop_progs();
        drop_fbo();
    }
    if (s_dpy != EGL_NO_DISPLAY) {
        if (s_ctx != EGL_NO_CONTEXT)
            eglMakeCurrent(s_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE,
                           EGL_NO_CONTEXT);
        if (s_surf != EGL_NO_SURFACE) eglDestroySurface(s_dpy, s_surf);
        if (s_ctx != EGL_NO_CONTEXT) eglDestroyContext(s_dpy, s_ctx);
        eglTerminate(s_dpy);
    }
    s_dpy = EGL_NO_DISPLAY;
    s_surf = EGL_NO_SURFACE;
    s_ctx = EGL_NO_CONTEXT;
    s_ready = 0;
}

#else /* no EGL/GLES headers at build time (e.g. the static CPU build) */

int vqg_gles_init(int w, int h)
{
    (void)w;
    (void)h;
    return vqg_backend_requested() == VQG_BACKEND_GLES ? -1 : 0;
}

int vqg_gles_ready(void) { return 0; }
const char *vqg_gles_renderer(void) { return "cpu (no EGL headers)"; }
void vqg_gles_set_state(int x1, int y1, int x2, int y2,
                        int clip_radius, int opa)
{
    (void)x1; (void)y1; (void)x2; (void)y2;
    (void)clip_radius; (void)opa;
}
void vqg_gles_begin(void) {}
void vqg_gles_fill_rect(int x, int y, int w, int h, uint32_t argb)
{
    (void)x; (void)y; (void)w; (void)h; (void)argb;
}
void vqg_gles_fill_rounded(int x, int y, int w, int h, int radius,
                           uint32_t argb, int opa)
{
    (void)x; (void)y; (void)w; (void)h; (void)radius; (void)argb; (void)opa;
}
void vqg_gles_fill_grad(int x, int y, int w, int h, int radius,
                        uint32_t top, uint32_t bottom, int opa)
{
    (void)x; (void)y; (void)w; (void)h; (void)radius;
    (void)top; (void)bottom; (void)opa;
}
void vqg_gles_draw_border(int x, int y, int w, int h, int radius, int width,
                          uint32_t argb, int opa)
{
    (void)x; (void)y; (void)w; (void)h; (void)radius; (void)width;
    (void)argb; (void)opa;
}
void vqg_gles_fill_circle(int cx, int cy, int r, uint32_t argb, int opa)
{
    (void)cx; (void)cy; (void)r; (void)argb; (void)opa;
}
void vqg_gles_draw_line(int x1, int y1, int x2, int y2, int width,
                        uint32_t argb, int opa)
{
    (void)x1; (void)y1; (void)x2; (void)y2; (void)width;
    (void)argb; (void)opa;
}
void vqg_gles_draw_arc(int cx, int cy, int r, int start_deg, int end_deg,
                       int width, uint32_t argb, int opa)
{
    (void)cx; (void)cy; (void)r; (void)start_deg; (void)end_deg;
    (void)width; (void)argb; (void)opa;
}
void vqg_gles_draw_a8(int x, int y, int w, int h, const uint8_t *alpha,
                     uint32_t argb)
{
    (void)x; (void)y; (void)w; (void)h; (void)alpha; (void)argb;
}
void vqg_gles_draw_a8_shear(int x, int y, int w, int h,
                            const uint8_t *alpha, uint32_t argb, int shear)
{
    (void)x; (void)y; (void)w; (void)h; (void)alpha; (void)argb; (void)shear;
}
void vqg_gles_draw_image(int x, int y, int w, int h, const void *pixels,
                         int sw, int sh, int mode, uint32_t tint)
{
    (void)x; (void)y; (void)w; (void)h; (void)pixels;
    (void)sw; (void)sh; (void)mode; (void)tint;
}
int vqg_gles_blit_frame(uint32_t *fb, int w, int h, int stride)
{
    (void)fb; (void)w; (void)h; (void)stride;
    return -1;
}
int vqg_gles_present(uint32_t *dst, int stride)
{
    (void)dst; (void)stride;
    return -1;
}
void vqg_gles_shutdown(void) {}

#endif
