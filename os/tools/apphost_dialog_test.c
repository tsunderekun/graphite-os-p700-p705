/* apphost_dialog_test — an Xlib "application with dialogs" for apphost tests.
 *
 * The main window is a normal 400x500 top-level. 800 ms after it is mapped the
 * client opens a 300x200 modal-looking dialog (WM_TRANSIENT_FOR=main,
 * _NET_WM_WINDOW_TYPE_DIALOG); every click on the main window opens one more
 * 220x120 dialog (up to 10, so apphost's per-task cap can be observed).
 * WM_DELETE_WINDOW destroys only that window; closing main ends the process.
 * The first dialog is opened once — after apphost closes it, it stays closed.
 *
 * Build: gcc -O1 -Wall -o /tmp/apphost_dialog_test apphost_dialog_test.c -lX11
 * Log:   APPHOST_TEST_LOG (default /tmp/apphost_dialog_test.log)
 */
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>

#define MAX_DLG 10

static Display *dpy;
static int screen;
static Window main_win;
static Window dlgs[MAX_DLG];
static int ndlgs;
static int dlg_seq;
static Atom wm_delete;
static GC gc;
static XFontStruct *font;
static FILE *logf;
static int dlg1_opened = 0;
static volatile sig_atomic_t want_dialog = 0;
static volatile sig_atomic_t want_min_dialog = 0;

static void on_usr1(int sig) {
    (void)sig;
    want_dialog = 1;
}

static void on_usr2(int sig) {
    (void)sig;
    want_min_dialog = 1;
}

static long now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static void note(const char *fmt, ...) {
    va_list ap;
    if (!logf) return;
    va_start(ap, fmt);
    vfprintf(logf, fmt, ap);
    va_end(ap);
    fputc('\n', logf);
    fflush(logf);
}

static void set_cardinal(Window w, const char *name, unsigned long value) {
    Atom a = XInternAtom(dpy, name, False);
    XChangeProperty(dpy, w, a, XA_CARDINAL, 32, PropModeReplace,
                    (unsigned char *)&value, 1);
}

static void set_atom(Window w, const char *name, const char *value) {
    Atom a = XInternAtom(dpy, name, False);
    Atom v = XInternAtom(dpy, value, False);
    XChangeProperty(dpy, w, a, XA_ATOM, 32, PropModeReplace,
                    (unsigned char *)&v, 1);
}

/* Label the window with its name and its current size: apphost resizes the
 * main window and moves dialogs, so the screenshot shows the real geometry. */
static void draw_window(Window w) {
    XWindowAttributes at;
    char *name = NULL;
    char buf[96];
    if (!XGetWindowAttributes(dpy, w, &at)) return;
    XClearWindow(dpy, w);
    XSetForeground(dpy, gc, 0x00202a33);
    XDrawRectangle(dpy, w, gc, 0, 0, at.width - 1, at.height - 1);
    if (!font) return;
    if (XFetchName(dpy, w, &name) && name) {
        XDrawString(dpy, w, gc, 12, 24, name, (int)strlen(name));
        XFree(name);
    }
    snprintf(buf, sizeof(buf), "%dx%d", at.width, at.height);
    XDrawString(dpy, w, gc, 12, 44, buf, (int)strlen(buf));
}

static Window make_window(const char *title, int w, int h, unsigned long bg,
                          Window parent_hint, int minw, int minh) {
    XSetWindowAttributes at;
    memset(&at, 0, sizeof(at));
    at.background_pixel = bg;
    at.event_mask = ExposureMask | ButtonPressMask | StructureNotifyMask |
                    KeyPressMask;
    Window win = XCreateWindow(dpy, DefaultRootWindow(dpy), 40, 40, w, h, 0,
                               CopyFromParent, InputOutput, CopyFromParent,
                               CWBackPixel | CWEventMask, &at);
    XStoreName(dpy, win, title);
    XSetWMProtocols(dpy, win, &wm_delete, 1);
    set_cardinal(win, "_NET_WM_PID", (unsigned long)getpid());
    if (parent_hint) {
        XSetTransientForHint(dpy, win, parent_hint);
        set_atom(win, "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_DIALOG");
    } else {
        set_atom(win, "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_NORMAL");
    }
    if (minw > 0 && minh > 0) {
        XSizeHints hints;
        memset(&hints, 0, sizeof(hints));
        hints.flags = PMinSize;
        hints.min_width = minw;
        hints.min_height = minh;
        XSetWMNormalHints(dpy, win, &hints);
        note("%s min-size %dx%d", title, minw, minh);
    }
    XMapWindow(dpy, win);
    note("%s 0x%lx %dx%d transient=0x%lx", title, (unsigned long)win, w, h,
         (unsigned long)parent_hint);
    return win;
}

static void open_dialog(int w, int h) {
    if (ndlgs >= MAX_DLG) {
        note("dialog limit reached");
        return;
    }
    char title[32];
    snprintf(title, sizeof(title), "apphost dialog %d", ++dlg_seq);
    dlgs[ndlgs++] = make_window(title, w, h,
                                w >= 300 ? 0x00cfe6f6 : 0x00f6dccf, main_win,
                                0, 0);
}

/* A dialog whose WM_NORMAL_HINTS minimum is wider than the content area:
 * apphost must keep the size and only clamp the position. */
static void open_min_dialog(void) {
    if (ndlgs >= MAX_DLG) return;
    char title[32];
    snprintf(title, sizeof(title), "apphost min dialog %d", ++dlg_seq);
    dlgs[ndlgs++] = make_window(title, 300, 120, 0x00d8f6cf, main_win, 500, 300);
}

static void destroy_window(Window w) {
    if (w == main_win) {
        note("destroy main");
        main_win = 0;
        XDestroyWindow(dpy, w);
        XFlush(dpy);
        return;
    }
    for (int i = 0; i < ndlgs; i++) {
        if (dlgs[i] != w) continue;
        note("destroy 0x%lx", (unsigned long)w);
        for (int k = i; k + 1 < ndlgs; k++) dlgs[k] = dlgs[k + 1];
        ndlgs--;
        break;
    }
    XDestroyWindow(dpy, w);
    XFlush(dpy);
}

int main(void) {
    const char *logpath = getenv("APPHOST_TEST_LOG");
    if (!logpath || !*logpath) logpath = "/tmp/apphost_dialog_test.log";
    logf = fopen(logpath, "w");

    dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "apphost_dialog_test: cannot open display\n");
        return 1;
    }
    screen = DefaultScreen(dpy);
    wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    gc = XCreateGC(dpy, DefaultRootWindow(dpy), 0, NULL);
    font = XLoadQueryFont(dpy, "fixed");
    if (font) XSetFont(dpy, gc, font->fid);
    /* SIGUSR1 opens one more dialog: the test can raise a dialog without
     * clicking a window it does not host. */
    signal(SIGUSR1, on_usr1);
    signal(SIGUSR2, on_usr2);
    note("pid=%d", (int)getpid());

    main_win = make_window("apphost test main", 400, 500, 0x00f4f2ef, 0, 0, 0);
    long open_at = now_ms() + 800;

    while (main_win) {
        while (XPending(dpy)) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            if (ev.type == ClientMessage &&
                (Atom)ev.xclient.data.l[0] == wm_delete) {
                destroy_window(ev.xclient.window);
            } else if (ev.type == Expose) {
                draw_window(ev.xexpose.window);
            } else if (ev.type == ButtonPress) {
                open_dialog(220, 120);
            } else if (ev.type == DestroyNotify) {
                if (ev.xdestroywindow.window == main_win) main_win = 0;
            }
        }
        if (!dlg1_opened && now_ms() >= open_at) {
            dlg1_opened = 1;
            open_dialog(300, 200);
        }
        if (want_dialog) {
            want_dialog = 0;
            open_dialog(220, 120);
        }
        if (want_min_dialog) {
            want_min_dialog = 0;
            open_min_dialog();
        }

        int fd = ConnectionNumber(dpy);
        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(fd, &rs);
        struct timeval tv = {0, 100000};
        if (select(fd + 1, &rs, NULL, NULL, &tv) < 0 && errno != EINTR) break;
        if (XPending(dpy) == 0) XFlush(dpy);
    }

    note("exit");
    if (logf) fclose(logf);
    XCloseDisplay(dpy);
    return 0;
}
