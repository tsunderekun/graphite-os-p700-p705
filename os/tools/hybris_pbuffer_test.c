#include <stdio.h>
#include <stdlib.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>

static void die(const char *what) {
    fprintf(stderr, "%s failed (EGL error 0x%04x)\n", what, eglGetError());
    exit(1);
}

int main(void) {
    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (dpy == EGL_NO_DISPLAY) die("eglGetDisplay");
    EGLint major, minor;
    if (!eglInitialize(dpy, &major, &minor)) die("eglInitialize");
    if (!eglBindAPI(EGL_OPENGL_ES_API)) die("eglBindAPI");

    const EGLint attrs[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
        EGL_NONE
    };
    EGLConfig config;
    EGLint count = 0;
    if (!eglChooseConfig(dpy, attrs, &config, 1, &count) || count < 1)
        die("eglChooseConfig");
    const EGLint pbuf[] = { EGL_WIDTH, 8, EGL_HEIGHT, 8, EGL_NONE };
    EGLSurface surface = eglCreatePbufferSurface(dpy, config, pbuf);
    if (surface == EGL_NO_SURFACE) die("eglCreatePbufferSurface");
    const EGLint ctxattrs[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    EGLContext context = eglCreateContext(dpy, config, EGL_NO_CONTEXT, ctxattrs);
    if (context == EGL_NO_CONTEXT) die("eglCreateContext");
    if (!eglMakeCurrent(dpy, surface, surface, context)) die("eglMakeCurrent");

    glViewport(0, 0, 8, 8);
    glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glFinish();
    unsigned char pixel[4] = {0};
    glReadPixels(4, 4, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    GLenum glerr = glGetError();
    printf("EGL %d.%d\nGL_RENDERER: %s\nGL_VERSION: %s\npixel: %u,%u,%u,%u\n",
           major, minor, (const char *)glGetString(GL_RENDERER),
           (const char *)glGetString(GL_VERSION), pixel[0], pixel[1], pixel[2], pixel[3]);
    if (glerr != GL_NO_ERROR) fprintf(stderr, "glGetError: 0x%x\n", glerr);
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(dpy, context);
    eglDestroySurface(dpy, surface);
    eglTerminate(dpy);
    return glerr == GL_NO_ERROR && pixel[0] > 200 && pixel[1] < 40 && pixel[2] < 40 ? 0 : 2;
}
