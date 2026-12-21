/* gles_blit.c - EGL/GLES2 blit probe for the future VQE GLES backend.
 *
 * Uploads an RGB565 canvas as a texture and draws it as one fullscreen quad
 * with a tiny shader, then reads the result back to PPM. This is the exact
 * shape of the accelerated backend: VQE keeps producing its RGB565 canvas,
 * the backend only replaces the CPU blit with a GPU blit.
 *
 * Runs on the host with Mesa llvmpipe/swrast (EGL surfaceless or pbuffer), so
 * the backend can be developed without the phone. Freedreno needs real Adreno
 * hardware; QEMU's virtio-gpu exposes virgl, not freedreno.
 *
 * Build: gcc -O2 -Wall -Wextra gles_blit.c -o gles_blit -lEGL -lGLESv2 -lm
 * Run:   EGL_PLATFORM=surfaceless ./gles_blit out.ppm
 */
#include <EGL/egl.h>
#include <GLES2/gl2.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 720
#define H 1560

static const char *VS =
    "attribute vec2 pos;\n"
    "varying vec2 uv;\n"
    "void main() {\n"
    "    uv = pos * 0.5 + 0.5;\n"
    "    gl_Position = vec4(pos, 0.0, 1.0);\n"
    "}\n";

static const char *FS =
    "precision mediump float;\n"
    "varying vec2 uv;\n"
    "uniform sampler2D tex;\n"
    "void main() {\n"
    "    gl_FragColor = vec4(texture2D(tex, uv).rgb, 1.0);\n"
    "}\n";

static GLuint compile(GLenum type, const char *src)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        fprintf(stderr, "shader: %s\n", log);
        exit(1);
    }
    return s;
}

int main(int argc, char **argv)
{
    const char *out_path = argc > 1 ? argv[1] : "gles-probe.ppm";

    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (d == EGL_NO_DISPLAY) {
        fprintf(stderr, "no EGL display (set EGL_PLATFORM=surfaceless)\n");
        return 1;
    }
    EGLint major = 0, minor = 0;
    if (!eglInitialize(d, &major, &minor)) {
        fprintf(stderr, "eglInitialize failed 0x%x\n", eglGetError());
        return 1;
    }
    printf("EGL %d.%d\n", major, minor);

    EGLint cfg_attr[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
        EGL_NONE,
    };
    EGLConfig cfg;
    EGLint n = 0;
    eglChooseConfig(d, cfg_attr, &cfg, 1, &n);
    if (n < 1) {
        fprintf(stderr, "no EGL config\n");
        return 1;
    }
    EGLint pb[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
    EGLSurface s = eglCreatePbufferSurface(d, cfg, pb);
    EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    EGLContext c = eglCreateContext(d, cfg, EGL_NO_CONTEXT, ctx_attr);
    if (s == EGL_NO_SURFACE || c == EGL_NO_CONTEXT || !eglMakeCurrent(d, s, s, c)) {
        fprintf(stderr, "egl surface/context failed 0x%x\n", eglGetError());
        return 1;
    }
    printf("GL_RENDERER %s\n", (const char *)glGetString(GL_RENDERER));
    printf("GL_VERSION  %s\n", (const char *)glGetString(GL_VERSION));

    /* The VQE canvas is RGB565: keep that exact format on the wire. */
    static unsigned short px[W * H];
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            unsigned r = (unsigned)(x * 31) / (W - 1);
            unsigned g = (unsigned)(y * 63) / (H - 1);
            unsigned b = (unsigned)((x + y) * 31) / (W + H - 2);
            px[y * W + x] = (unsigned short)((r << 11) | (g << 5) | b);
        }
    }
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, W, H, 0, GL_RGB,
                 GL_UNSIGNED_SHORT_5_6_5, px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    GLuint prog = glCreateProgram();
    glAttachShader(prog, compile(GL_VERTEX_SHADER, VS));
    glAttachShader(prog, compile(GL_FRAGMENT_SHADER, FS));
    glBindAttribLocation(prog, 0, "pos");
    glLinkProgram(prog);
    GLint linked = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        fprintf(stderr, "link failed\n");
        return 1;
    }
    glUseProgram(prog);
    glUniform1i(glGetUniformLocation(prog, "tex"), 0);

    static const float quad[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, quad);
    glViewport(0, 0, W, H);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glFinish();

    unsigned char *out = malloc((size_t)W * H * 4);
    if (!out) return 1;
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, out);
    FILE *f = fopen(out_path, "wb");
    if (!f) {
        perror(out_path);
        return 1;
    }
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    int non_black = 0;
    for (int y = H - 1; y >= 0; y--) {
        for (int x = 0; x < W; x++) {
            const unsigned char *p = &out[((size_t)y * W + x) * 4];
            if (p[0] || p[1] || p[2]) non_black++;
            fwrite(p, 1, 3, f);
        }
    }
    fclose(f);
    free(out);
    printf("wrote %s (%d non-black pixels)\n", out_path, non_black);

    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglTerminate(d);
    return non_black > 0 ? 0 : 1;
}
