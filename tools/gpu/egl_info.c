/* egl_info.c - step-by-step EGL/GLES2 bring-up probe for the phone.
 *
 * Prints where EGL/GLES stops working on the device:
 *   stage 1  client extensions (EGL_NO_DISPLAY)
 *   stage 2  EGL devices (EGL_EXT_device_enumeration)
 *   stage 3  display + eglInitialize + driver strings
 *   stage 4  config + context + eglMakeCurrent + GL_VENDOR/GL_RENDERER
 *   stage 5  clear + glReadPixels on an FBO
 *
 * Usage:
 *   EGL_PLATFORM=surfaceless|device|default  STAGES=5 ./egl_info
 * Exit 0 when every requested stage passed.
 *
 * Build (device, dynamic musl):
 *   /root/zig/zig cc -target aarch64-linux-musl -dynamic-linker /lib/ld-musl-aarch64.so.1 \
 *       -I/root/build/mesa/gl-include -L/root/build/mesa/gl-lib \
 *       -Wl,-rpath,/usr/lib -o egl_info egl_info.c -lEGL -lGLESv2
 */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <EGL/eglmesaext.h>
#include <GLES2/gl2.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef EGL_PLATFORM_SURFACELESS_MESA
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#endif

static const char *egl_str(int e)
{
	switch (e) {
	case EGL_SUCCESS: return "SUCCESS";
	case EGL_NOT_INITIALIZED: return "NOT_INITIALIZED";
	case EGL_BAD_ACCESS: return "BAD_ACCESS";
	case EGL_BAD_ALLOC: return "BAD_ALLOC";
	case EGL_BAD_ATTRIBUTE: return "BAD_ATTRIBUTE";
	case EGL_BAD_CONFIG: return "BAD_CONFIG";
	case EGL_BAD_CONTEXT: return "BAD_CONTEXT";
	case EGL_BAD_CURRENT_SURFACE: return "BAD_CURRENT_SURFACE";
	case EGL_BAD_DISPLAY: return "BAD_DISPLAY";
	case EGL_BAD_MATCH: return "BAD_MATCH";
	case EGL_BAD_NATIVE_PIXMAP: return "BAD_NATIVE_PIXMAP";
	case EGL_BAD_NATIVE_WINDOW: return "BAD_NATIVE_WINDOW";
	case EGL_BAD_PARAMETER: return "BAD_PARAMETER";
	case EGL_BAD_SURFACE: return "BAD_SURFACE";
	case EGL_CONTEXT_LOST: return "CONTEXT_LOST";
	default: return "?";
	}
}

static const char *gl_str(GLenum e)
{
	switch (e) {
	case GL_NO_ERROR: return "NO_ERROR";
	case GL_INVALID_ENUM: return "INVALID_ENUM";
	case GL_INVALID_VALUE: return "INVALID_VALUE";
	case GL_INVALID_OPERATION: return "INVALID_OPERATION";
	case GL_OUT_OF_MEMORY: return "OUT_OF_MEMORY";
	case GL_INVALID_FRAMEBUFFER_OPERATION: return "INVALID_FRAMEBUFFER_OPERATION";
	default: return "?";
	}
}

int main(void)
{
	const char *plat = getenv("EGL_PLATFORM");
	int stages = getenv("STAGES") ? atoi(getenv("STAGES")) : 9;
	if (!plat || !*plat)
		plat = "default";

	/* ---- stage 1: client extensions ---- */
	printf("[1] client extensions:\n    %s\n",
	       eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS));
	if (stages <= 1)
		return 0;

	PFNEGLQUERYDEVICESEXTPROC query_devices =
		(PFNEGLQUERYDEVICESEXTPROC)eglGetProcAddress("eglQueryDevicesEXT");
	PFNEGLQUERYDEVICESTRINGEXTPROC query_dev_string =
		(PFNEGLQUERYDEVICESTRINGEXTPROC)eglGetProcAddress("eglQueryDeviceStringEXT");
	PFNEGLGETPLATFORMDISPLAYEXTPROC get_platform_display =
		(PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");

	/* ---- stage 2: devices ---- */
	EGLDeviceEXT devs[8];
	EGLint ndev = 0;
	if (query_devices && query_dev_string) {
		if (query_devices(8, devs, &ndev) != EGL_TRUE) {
			EGLint e = eglGetError();
			printf("[2] eglQueryDevicesEXT failed: 0x%x (%s)\n", e, egl_str(e));
			ndev = 0;
		} else {
			printf("[2] EGL devices: %d\n", (int)ndev);
			for (int i = 0; i < ndev; i++) {
				printf("    dev%d: drm=%s render=%s driver=%s\n", i,
				       query_dev_string(devs[i], EGL_DRM_DEVICE_FILE_EXT) ?: "-",
				       query_dev_string(devs[i], EGL_DRM_RENDER_NODE_FILE_EXT) ?: "-",
				       query_dev_string(devs[i], EGL_DRIVER_NAME_EXT) ?: "-");
			}
		}
	} else {
		printf("[2] device enumeration not exported by eglGetProcAddress\n");
	}
	if (stages <= 2)
		return 0;

	/* ---- stage 3: display + initialize ---- */
	EGLDisplay dpy = EGL_NO_DISPLAY;
	if (!strcmp(plat, "surfaceless")) {
		if (get_platform_display)
			dpy = get_platform_display(EGL_PLATFORM_SURFACELESS_MESA,
						   EGL_DEFAULT_DISPLAY, NULL);
		if (dpy == EGL_NO_DISPLAY)
			dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	} else if (!strcmp(plat, "device")) {
		if (get_platform_display && ndev > 0)
			dpy = get_platform_display(EGL_PLATFORM_DEVICE_EXT, devs[0], NULL);
	} else {
		dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	}
	printf("[3] platform=%s display=%p\n", plat, (void *)dpy);
	if (dpy == EGL_NO_DISPLAY) {
		EGLint e = eglGetError();
		printf("[3] FAIL: no EGL display (0x%x %s)\n", e, egl_str(e));
		return 3;
	}
	EGLint maj = 0, min = 0;
	if (eglInitialize(dpy, &maj, &min) != EGL_TRUE) {
		EGLint e = eglGetError();
		printf("[3] FAIL: eglInitialize 0x%x (%s)\n", e, egl_str(e));
		return 3;
	}
	printf("[3] EGL %d.%d vendor=%s\n    version=%s\n    apis=%s\n",
	       maj, min, eglQueryString(dpy, EGL_VENDOR),
	       eglQueryString(dpy, EGL_VERSION),
	       eglQueryString(dpy, EGL_CLIENT_APIS));
	const char *dpy_ext = eglQueryString(dpy, EGL_EXTENSIONS);
	printf("    dpy_ext=%s\n", dpy_ext ? dpy_ext : "-");
	if (stages <= 3)
		return 0;

	/* ---- stage 4: config + context ---- */
	const EGLint cfg_attr[] = {
		EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
		EGL_NONE
	};
	EGLConfig cfg = NULL;
	EGLint ncfg = 0;
	if (eglChooseConfig(dpy, cfg_attr, &cfg, 1, &ncfg) != EGL_TRUE || ncfg < 1) {
		EGLint e = eglGetError();
		printf("[4] FAIL: eglChooseConfig 0x%x (%s) n=%d\n", e, egl_str(e), (int)ncfg);
		/* try without surface type */
		const EGLint cfg2[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE };
		if (eglChooseConfig(dpy, cfg2, &cfg, 1, &ncfg) != EGL_TRUE || ncfg < 1) {
			e = eglGetError();
			printf("[4] FAIL: eglChooseConfig(2) 0x%x (%s) n=%d\n", e, egl_str(e), (int)ncfg);
			return 4;
		}
	}
	if (eglBindAPI(EGL_OPENGL_ES_API) != EGL_TRUE) {
		EGLint e = eglGetError();
		printf("[4] FAIL: eglBindAPI 0x%x (%s)\n", e, egl_str(e));
		return 4;
	}
	EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
	if (ctx == EGL_NO_CONTEXT) {
		EGLint e = eglGetError();
		printf("[4] FAIL: eglCreateContext 0x%x (%s)\n", e, egl_str(e));
		return 4;
	}
	if (eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx) != EGL_TRUE) {
		EGLint e = eglGetError();
		printf("[4] FAIL: eglMakeCurrent 0x%x (%s)\n", e, egl_str(e));
		return 4;
	}
	printf("[4] GL_VENDOR=%s\n    GL_RENDERER=%s\n    GL_VERSION=%s\n",
	       glGetString(GL_VENDOR), glGetString(GL_RENDERER), glGetString(GL_VERSION));
	if (stages <= 4)
		return 0;

	/* ---- stage 5: clear + read back through an FBO ---- */
	GLuint tex = 0, fbo = 0;
	GLint max = 0;
	glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max);
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
	GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
	if (st != GL_FRAMEBUFFER_COMPLETE) {
		printf("[5] FAIL: FBO incomplete 0x%x\n", st);
		return 5;
	}
	glViewport(0, 0, 16, 16);
	glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT);
	unsigned char px[4] = { 0, 0, 0, 0 };
	glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
	GLenum err = glGetError();
	printf("[5] max_tex=%d readback=%d,%d,%d,%d glerr=%s\n", max,
	       px[0], px[1], px[2], px[3], gl_str(err));
	int ok = px[0] > 40 && px[1] > 90 && px[2] > 150;
	printf("%s\n", ok ? "EGL_GL_OK" : "EGL_GL_BAD_PIXELS");
	return ok ? 0 : 5;
}
