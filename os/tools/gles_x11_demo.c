// gles_x11_demo.c - animated GLES2 demo on the vendor Adreno 200 stack via
// libhybris' X11 EGL platform (16-bit RGB565 X window for the P705 fbdev root).
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}
static void die(const char *s) {
    fprintf(stderr, "%s failed (EGL 0x%04x)\n", s, eglGetError());
    exit(1);
}

int main(int argc, char **argv) {
    int frames = 600;
    if (argc == 3 && !strcmp(argv[1], "--frames")) frames = atoi(argv[2]);
    if (frames < 1) return 2;

    Display *x = XOpenDisplay(NULL);
    if (!x) { fprintf(stderr, "XOpenDisplay failed\n"); return 1; }
    int screen = DefaultScreen(x);
    Window root = RootWindow(x, screen);

    EGLDisplay d = eglGetDisplay((EGLNativeDisplayType)x);
    if (d == EGL_NO_DISPLAY) die("eglGetDisplay");
    EGLint ma, mi;
    if (!eglInitialize(d, &ma, &mi)) die("eglInitialize");
    if (!eglBindAPI(EGL_OPENGL_ES_API)) die("eglBindAPI");

    const EGLint ca[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
                         EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                         EGL_RED_SIZE, 5, EGL_GREEN_SIZE, 6, EGL_BLUE_SIZE, 5,
                         EGL_ALPHA_SIZE, 0, EGL_NONE};
    EGLConfig cfg;
    EGLint n = 0;
    if (!eglChooseConfig(d, ca, &cfg, 1, &n) || !n) die("eglChooseConfig");

    EGLint vid = 0;
    eglGetConfigAttrib(d, cfg, EGL_NATIVE_VISUAL_ID, &vid);
    XVisualInfo vit;
    memset(&vit, 0, sizeof(vit));
    vit.visualid = (VisualID)vid;
    int vn = 0;
    XVisualInfo *vi = XGetVisualInfo(x, VisualIDMask, &vit, &vn);
    if (!vi || vn < 1) { fprintf(stderr, "no visual for 0x%x\n", vid); return 1; }
    Colormap cmap = XCreateColormap(x, root, vi->visual, AllocNone);
    XSetWindowAttributes swa;
    memset(&swa, 0, sizeof(swa));
    swa.colormap = cmap;
    swa.background_pixel = 0;
    swa.border_pixel = 0;
    swa.event_mask = ExposureMask | StructureNotifyMask | KeyPressMask;
    Window w = XCreateWindow(x, root, 0, 0, 480, 800, 0, vi->depth, InputOutput,
                             vi->visual, CWColormap | CWBackPixel | CWBorderPixel | CWEventMask, &swa);
    XStoreName(x, w, "graphite GLES demo");
    XMapWindow(x, w);
    XSync(x, False);
    XWindowAttributes wa;
    XGetWindowAttributes(x, w, &wa);

    EGLSurface s = eglCreateWindowSurface(d, cfg, (EGLNativeWindowType)w, NULL);
    if (s == EGL_NO_SURFACE) die("eglCreateWindowSurface");
    const EGLint xa[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext ctx = eglCreateContext(d, cfg, EGL_NO_CONTEXT, xa);
    if (ctx == EGL_NO_CONTEXT) die("eglCreateContext");
    if (!eglMakeCurrent(d, s, s, ctx)) die("eglMakeCurrent");

    /* Constant-colour shader: no uniforms, so nothing can be silently
       uninitialised on this old driver. */
    const char *vs = "attribute vec2 p; void main(){gl_Position=vec4(p,0.0,1.0);}";
    const char *fs = "precision mediump float;"
                     "void main(){gl_FragColor=vec4(0.1,0.75,0.35,1.0);}";
    GLuint v = glCreateShader(GL_VERTEX_SHADER), f = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(v, 1, &vs, NULL); glCompileShader(v);
    glShaderSource(f, 1, &fs, NULL); glCompileShader(f);
    GLint ok = 0;
    glGetShaderiv(v, GL_COMPILE_STATUS, &ok);
    if (!ok) { fprintf(stderr, "vertex shader failed\n"); return 1; }
    glGetShaderiv(f, GL_COMPILE_STATUS, &ok);
    if (!ok) { fprintf(stderr, "fragment shader failed\n"); return 1; }
    GLuint p = glCreateProgram();
    glAttachShader(p, v); glAttachShader(p, f);
    glBindAttribLocation(p, 0, "p");
    glLinkProgram(p);
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { fprintf(stderr, "link failed\n"); return 1; }
    glUseProgram(p);
    glViewport(0, 0, 480, 800);

    const GLfloat base[3][2] = {{0.0f, 0.8f}, {-0.9f, -0.8f}, {0.9f, -0.8f}};
    GLfloat verts[6];
    GLuint vbo = 0;
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
    glEnableVertexAttribArray(0);

    double t0 = now_ms(), last = t0;
    printf("EGL %d.%d, GL_RENDERER %s, window %dx%d depth %d\n", ma, mi,
           (const char *)glGetString(GL_RENDERER), wa.width, wa.height, wa.depth);
    for (int i = 0; i < frames; ++i) {
        double t = (now_ms() - t0) / 1000.0;
        double a = t * 1.7, c = cos(a), sn = sin(a);
        for (int k = 0; k < 3; ++k) {
            verts[k * 2] = (GLfloat)(base[k][0] * c - base[k][1] * sn);
            verts[k * 2 + 1] = (GLfloat)(base[k][0] * sn + base[k][1] * c);
        }
        glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(verts), verts);
        glClearColor(0.02f, 0.03f, 0.08f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        if (!eglSwapBuffers(d, s)) die("eglSwapBuffers");
        if ((i + 1) % 60 == 0) {
            double tn = now_ms();
            printf("frame %d: %.1f fps (last 60: %.1f)\n", i + 1,
                   (i + 1) * 1000.0 / (tn - t0), 60.0 * 1000.0 / (tn - last));
            last = tn;
        }
    }
    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(d, ctx);
    eglDestroySurface(d, s);
    eglTerminate(d);
    XDestroyWindow(x, w);
    XCloseDisplay(x);
    return 0;
}
