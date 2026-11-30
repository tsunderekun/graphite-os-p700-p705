#define _POSIX_C_SOURCE 200809L
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void fail(const char *s) { fprintf(stderr, "%s (EGL 0x%04x)\n", s, eglGetError()); exit(1); }
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec*1000.0+t.tv_nsec/1e6; }
static int cmp(const void *a,const void *b) { double x=*(const double*)a,y=*(const double*)b; return (x>y)-(x<y); }

int main(int argc, char **argv) {
    int frames=120, shm=-1;
    for (int i=1;i<argc;i++) {
        if (!strcmp(argv[i],"--shm")) shm=1;
        else if (!strcmp(argv[i],"--no-shm")) shm=0;
        else if (!strcmp(argv[i],"--frames") && i+1<argc) frames=atoi(argv[++i]);
        else { fprintf(stderr,"usage: %s [--shm|--no-shm] [--frames N]\n",argv[0]); return 2; }
    }
    if (frames<1 || frames>100000) return 2;
    if (shm>=0) { if(shm) unsetenv("HYBRIS_X11_DISABLE_SHM"); else setenv("HYBRIS_X11_DISABLE_SHM","1",1); }
    Display *x=XOpenDisplay(NULL); if(!x) { fprintf(stderr,"XOpenDisplay failed\n"); return 1; }
    int screen=DefaultScreen(x); Window root=RootWindow(x,screen);
    EGLDisplay d=eglGetDisplay((EGLNativeDisplayType)x); if(d==EGL_NO_DISPLAY) fail("eglGetDisplay");
    EGLint ma,mi; if(!eglInitialize(d,&ma,&mi)) fail("eglInitialize");
    if(!eglBindAPI(EGL_OPENGL_ES_API)) fail("eglBindAPI");
    const EGLint ca[]={EGL_SURFACE_TYPE,EGL_WINDOW_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,EGL_RED_SIZE,5,EGL_GREEN_SIZE,6,EGL_BLUE_SIZE,5,EGL_ALPHA_SIZE,0,EGL_NONE};
    EGLConfig c; EGLint n=0; if(!eglChooseConfig(d,ca,&c,1,&n)||!n) fail("eglChooseConfig");
    EGLint cr=0,cg=0,cb=0,calpha=0,cdepth=0;
    eglGetConfigAttrib(d,c,EGL_RED_SIZE,&cr); eglGetConfigAttrib(d,c,EGL_GREEN_SIZE,&cg);
    eglGetConfigAttrib(d,c,EGL_BLUE_SIZE,&cb); eglGetConfigAttrib(d,c,EGL_ALPHA_SIZE,&calpha);
    eglGetConfigAttrib(d,c,EGL_BUFFER_SIZE,&cdepth);
    /* Match the X window visual to the config: the hybris X11 platform expects
       a 32-bit RGBA visual, and a default 24-bit window gives EGL_BAD_MATCH. */
    EGLint vid=0; eglGetConfigAttrib(d,c,EGL_NATIVE_VISUAL_ID,&vid);
    XVisualInfo vit; memset(&vit,0,sizeof(vit)); vit.visualid=(VisualID)vid;
    int vn=0; XVisualInfo *vi=XGetVisualInfo(x,VisualIDMask,&vit,&vn);
    if(!vi || vn<1) { fprintf(stderr,"no X visual for EGL_NATIVE_VISUAL_ID 0x%x\n",vid); return 1; }
    Colormap cmap=XCreateColormap(x,root,vi->visual,AllocNone);
    XSetWindowAttributes swa; memset(&swa,0,sizeof(swa));
    swa.colormap=cmap; swa.background_pixel=0; swa.border_pixel=0;
    swa.event_mask=ExposureMask|StructureNotifyMask|KeyPressMask;
    Window w=XCreateWindow(x,root,0,0,480,800,0,vi->depth,InputOutput,vi->visual,
                           CWColormap|CWBackPixel|CWBorderPixel|CWEventMask,&swa);
    XStoreName(x,w,"libhybris X11 GLES2 test"); XMapWindow(x,w); XSync(x,False);
    XWindowAttributes wa; XGetWindowAttributes(x,w,&wa);
    printf("config r%d g%d b%d a%d buf%d; window depth=%d visual=0x%lx\n",
           cr,cg,cb,calpha,cdepth,wa.depth,(unsigned long)XVisualIDFromVisual(wa.visual));
    EGLSurface s=eglCreateWindowSurface(d,c,(EGLNativeWindowType)w,NULL); if(s==EGL_NO_SURFACE) fail("eglCreateWindowSurface");
    const EGLint xa[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE}; EGLContext ctx=eglCreateContext(d,c,EGL_NO_CONTEXT,xa); if(ctx==EGL_NO_CONTEXT) fail("eglCreateContext");
    if(!eglMakeCurrent(d,s,s,ctx)) fail("eglMakeCurrent");
    const char *vs="attribute vec2 p; void main(){gl_Position=vec4(p,0.0,1.0);}";
    const char *fs="precision mediump float; void main(){gl_FragColor=vec4(0.1,0.7,0.3,1.0);} ";
    GLuint v=glCreateShader(GL_VERTEX_SHADER),f=glCreateShader(GL_FRAGMENT_SHADER); glShaderSource(v,1,&vs,NULL); glCompileShader(v); glShaderSource(f,1,&fs,NULL); glCompileShader(f);
    GLint ok=0; glGetShaderiv(v,GL_COMPILE_STATUS,&ok); if(!ok){fprintf(stderr,"vertex shader compile failed\n");return 1;} glGetShaderiv(f,GL_COMPILE_STATUS,&ok); if(!ok){fprintf(stderr,"fragment shader compile failed\n");return 1;}
    GLuint p=glCreateProgram(); glAttachShader(p,v); glAttachShader(p,f); glBindAttribLocation(p,0,"p"); glLinkProgram(p); glGetProgramiv(p,GL_LINK_STATUS,&ok); if(!ok){fprintf(stderr,"program link failed\n");return 1;}
    const GLfloat verts[]={0,0.8f,-0.8f,-0.7f,0.8f,-0.7f};
    GLuint vbo=0; glGenBuffers(1,&vbo); glBindBuffer(GL_ARRAY_BUFFER,vbo);
    glBufferData(GL_ARRAY_BUFFER,sizeof(verts),verts,GL_STATIC_DRAW);
    glUseProgram(p); glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,0,0); glEnableVertexAttribArray(0);
    printf("gl setup error: 0x%x\n", glGetError());
    glViewport(0,0,480,800); glViewport(0,0,480,800);
    double *times=calloc((size_t)frames,sizeof(*times)); if(!times)return 1;
    printf("EGL %d.%d\nGL_RENDERER: %s\nEGL_EXTENSIONS: %s\nframes: %d; shm: %s\n",ma,mi,glGetString(GL_RENDERER),eglQueryString(d,EGL_EXTENSIONS),frames,shm<0?"default":shm?"enabled":"disabled");
    for(int i=0;i<frames;i++){ glClearColor(0.02f,0.03f,0.08f,1); glClear(GL_COLOR_BUFFER_BIT); glDrawArrays(GL_TRIANGLES,0,3);
        double a=now_ms(); if(!eglSwapBuffers(d,s))fail("eglSwapBuffers"); times[i]=now_ms()-a; }
    qsort(times,(size_t)frames,sizeof(*times),cmp); printf("eglSwapBuffers ms: p50=%.3f p95=%.3f\n",times[(frames-1)*50/100],times[(frames-1)*95/100]);
    free(times); eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT); eglDestroyContext(d,ctx); eglDestroySurface(d,s); eglTerminate(d); XDestroyWindow(x,w); XCloseDisplay(x); return 0;
}
