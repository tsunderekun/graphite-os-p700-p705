#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <dlfcn.h>
#include <hybris/common/binding.h>

static int frames = 3;

static void egl_fail(const char *what) {
    fprintf(stderr, "%s failed (EGL error 0x%04x)\n", what, eglGetError());
}

static double elapsed_ms(struct timespec a, struct timespec b) {
    return (b.tv_sec - a.tv_sec) * 1000.0 + (b.tv_nsec - a.tv_nsec) / 1000000.0;
}

int main(int argc, char **argv) {
    int platform_window = 0;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            char *end = NULL;
            long n = strtol(argv[++i], &end, 10);
            if (!end || *end || n < 1 || n > 10000) {
                fprintf(stderr, "bad --frames value\n");
                return 2;
            }
            frames = (int)n;
        } else if (strcmp(argv[i], "--platform-window") == 0) {
            platform_window = 1;
        } else {
            fprintf(stderr, "usage: %s [--frames N] [--platform-window]\n", argv[0]);
            return 2;
        }
    }

    int rc = 1, initialized = 0, current = 0;
    EGLDisplay dpy = EGL_NO_DISPLAY;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    EGLint major = 0, minor = 0, count = 0;

    dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (dpy == EGL_NO_DISPLAY) { egl_fail("eglGetDisplay"); goto done; }
    if (!eglInitialize(dpy, &major, &minor)) { egl_fail("eglInitialize"); goto done; }
    initialized = 1;
    if (!eglBindAPI(EGL_OPENGL_ES_API)) { egl_fail("eglBindAPI"); goto done; }

    /* Request the native-window path and allow either common framebuffer format. */
    const EGLint attrs[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_NONE
    };
    EGLConfig config;
    if (!eglChooseConfig(dpy, attrs, &config, 1, &count) || count < 1) {
        egl_fail("eglChooseConfig"); goto done;
    }
    EGLint red = 0, green = 0, blue = 0, alpha = 0, depth = 0;
    eglGetConfigAttrib(dpy, config, EGL_RED_SIZE, &red);
    eglGetConfigAttrib(dpy, config, EGL_GREEN_SIZE, &green);
    eglGetConfigAttrib(dpy, config, EGL_BLUE_SIZE, &blue);
    eglGetConfigAttrib(dpy, config, EGL_ALPHA_SIZE, &alpha);
    eglGetConfigAttrib(dpy, config, EGL_BUFFER_SIZE, &depth);

    /* With HYBRIS_EGLPLATFORM=null, a null window asks the adapter to create
       android_createDisplaySurface() (FramebufferNativeWindow). With the fbdev
       platform, --platform-window lets the adapter build its own fb0 window. */
    EGLNativeWindowType nw = 0;
    if (!platform_window) {
        void *libui = android_dlopen("libui.so", RTLD_LAZY);
        if (!libui) {
            fprintf(stderr, "android_dlopen(libui.so): %s\n", android_dlerror());
            goto done;
        }
        typedef void *(*create_display_t)(void);
        void *gr = android_dlopen("/system/lib/hw/gralloc.msm7x27a.so", RTLD_LAZY);
        printf("gralloc.msm7x27a: %p (%s)\n", gr, gr ? "ok" : android_dlerror());
        void *gr2 = android_dlopen("/system/lib/hw/gralloc.u0.so", RTLD_LAZY);
        printf("gralloc.u0: %p (%s)\n", gr2, gr2 ? "ok" : android_dlerror());
        create_display_t create_display =
            (create_display_t)android_dlsym(libui, "android_createDisplaySurface");
        if (!create_display) {
            fprintf(stderr, "android_dlsym(android_createDisplaySurface): %s\n",
                    android_dlerror());
            goto done;
        }
        nw = (EGLNativeWindowType)create_display();
        printf("native window: %p\n", (void *)nw);
        if (!nw) {
            fprintf(stderr, "android_createDisplaySurface returned NULL\n");
            goto done;
        }
    } else {
        printf("platform window: adapter creates it\n");
    }
    const EGLint winattrs[] = { EGL_NONE };
    surface = eglCreateWindowSurface(dpy, config, nw, winattrs);
    if (surface == EGL_NO_SURFACE) { egl_fail("eglCreateWindowSurface(native)"); goto done; }
    const EGLint ctxattrs[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    context = eglCreateContext(dpy, config, EGL_NO_CONTEXT, ctxattrs);
    if (context == EGL_NO_CONTEXT) { egl_fail("eglCreateContext"); goto done; }
    if (!eglMakeCurrent(dpy, surface, surface, context)) { egl_fail("eglMakeCurrent"); goto done; }
    current = 1;

    EGLint width = 0, height = 0;
    if (!eglQuerySurface(dpy, surface, EGL_WIDTH, &width) ||
        !eglQuerySurface(dpy, surface, EGL_HEIGHT, &height)) {
        egl_fail("eglQuerySurface(size)"); goto done;
    }
    printf("EGL %d.%d; window %dx%d; config RGB%d%d%d A%d (buffer %d)\n",
           major, minor, width, height, red, green, blue, alpha, depth);
    printf("GL_RENDERER: %s\nGL_VERSION: %s\n",
           (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION));

    glViewport(0, 0, width, height);
    /* Distinct broad bands plus corner squares make orientation/coverage visible. */
    const GLfloat colors[4][4] = {
        {1.f, 0.f, 0.f, 1.f}, {0.f, 1.f, 0.f, 1.f},
        {0.f, 0.f, 1.f, 1.f}, {1.f, 1.f, 0.f, 1.f}
    };
    for (int i = 0; i < frames; ++i) {
        for (int band = 0; band < 4; ++band) {
            glEnable(GL_SCISSOR_TEST);
            glScissor(0, (height * band) / 4, width,
                      (height * (band + 1)) / 4 - (height * band) / 4);
            glClearColor(colors[band][0], colors[band][1], colors[band][2], colors[band][3]);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        glDisable(GL_SCISSOR_TEST);
        /* White center marker. */
        glScissor(width / 3, height / 3, width / 3, height / 3);
        glEnable(GL_SCISSOR_TEST);
        glClearColor(1.f, 1.f, 1.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
        GLenum ge = glGetError();
        if (ge != GL_NO_ERROR) {
            fprintf(stderr, "GL error before swap: 0x%x (frame %d)\n", ge, i + 1);
            goto done;
        }
        struct timespec start, end;
        clock_gettime(CLOCK_MONOTONIC, &start);
        if (!eglSwapBuffers(dpy, surface)) { egl_fail("eglSwapBuffers"); goto done; }
        clock_gettime(CLOCK_MONOTONIC, &end);
        printf("swap %d/%d: %.3f ms\n", i + 1, frames, elapsed_ms(start, end));
    }
    rc = 0;

done:
    if (current && !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT))
        egl_fail("eglMakeCurrent(NO)");
    if (context != EGL_NO_CONTEXT && !eglDestroyContext(dpy, context)) egl_fail("eglDestroyContext");
    if (surface != EGL_NO_SURFACE && !eglDestroySurface(dpy, surface)) egl_fail("eglDestroySurface");
    if (initialized && !eglTerminate(dpy)) egl_fail("eglTerminate");
    return rc;
}
