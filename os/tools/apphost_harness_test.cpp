// apphost_harness_test — a minimal stand-in for the shell window, used to
// drive src/apphost.cpp from a host Xvfb display. It is NOT part of the shell
// build (host-build.sh only compiles src/ and screens/): it exists so the
// apphost window model (main + dialogs, focus, Esc/Back, Home/resume) can be
// tested with a real X client without touching src/app.cpp.
//
//   g++ -std=c++17 -Iinclude -o /tmp/apphost_harness tools/apphost_harness_test.cpp src/apphost.cpp -lX11 -lXtst
//   APPHOST_TEST_CMD=/tmp/apphost_dialog_test DISPLAY=:95 /tmp/apphost_harness
//
// Keys are read from the shell window itself, so the test can deliver them
// with `xdotool key --window <shell>`.
#include "graphite.h"
#include "apphost.h"
#include "osk.h"
#include "notify.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/XF86keysym.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/select.h>

// The only App members apphost.cpp needs.
App app;

void App::toast(const char *text, unsigned ms) {
    std::fprintf(stderr, "harness toast: %s (%u ms)\n", text, ms);
}

// osk / notifications are not part of this harness.
bool osk_visible() { return false; }
void osk_hide() {}
uint32_t notify_push(const NotifySpec &) { return 0; }

static unsigned ms_now() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

int main() {
    const char *cmd = std::getenv("APPHOST_TEST_CMD");
    if (!cmd || !*cmd) cmd = "/tmp/apphost_dialog_test";

    app.dpy = XOpenDisplay(nullptr);
    if (!app.dpy) {
        std::fprintf(stderr, "harness: cannot open display\n");
        return 1;
    }
    app.W = 480;
    app.H = 800;
    int scr = DefaultScreen(app.dpy);
    XSetWindowAttributes at;
    std::memset(&at, 0, sizeof at);
    at.override_redirect = True;
    at.background_pixel = BlackPixel(app.dpy, scr);
    at.event_mask = ButtonPressMask | KeyPressMask | KeyReleaseMask |
                    StructureNotifyMask | ExposureMask;
    app.win = XCreateWindow(app.dpy, RootWindow(app.dpy, scr), 0, 0, app.W,
                            app.H, 0, CopyFromParent, InputOutput,
                            CopyFromParent,
                            CWOverrideRedirect | CWBackPixel | CWEventMask,
                            &at);
    XStoreName(app.dpy, app.win, "graphite harness");
    XSelectInput(app.dpy, RootWindow(app.dpy, scr), SubstructureNotifyMask);
    XMapRaised(app.dpy, app.win);
    XSetInputFocus(app.dpy, app.win, RevertToParent, CurrentTime);
    XFlush(app.dpy);

    app.now = ms_now();
    if (!apphost_launch(cmd)) {
        std::fprintf(stderr, "harness: apphost_launch failed\n");
        return 1;
    }
    std::fprintf(stderr, "harness: launched '%s'\n", cmd);

    int fd = ConnectionNumber(app.dpy);
    while (app.running) {
        while (XPending(app.dpy)) {
            XEvent ev;
            XNextEvent(app.dpy, &ev);
            switch (ev.type) {
            case MapNotify:
                if (ev.xmap.window != app.win) apphost_on_map(ev.xmap.window);
                break;
            case DestroyNotify:
                if (ev.xdestroywindow.window == app.win) app.running = false;
                else apphost_on_destroy(ev.xdestroywindow.window);
                break;
            case UnmapNotify:
                if (ev.xunmap.window != app.win) apphost_on_unmap(ev.xunmap.window);
                break;
            case KeyPress: {
                KeySym ks = XLookupKeysym(&ev.xkey, 0);
                apphost_note_key((int)ks, true);
                if (ks == XK_Escape) {
                    apphost_close();
                } else if (ks == XF86XK_Back) {
                    if (!apphost_back()) apphost_close();
                } else if (ks == XK_Home || ks == XF86XK_HomePage) {
                    apphost_suspend();
                } else if (ks == XK_r) {
                    apphost_resume();
                }
                break;
            }
            case KeyRelease: {
                KeySym ks = XLookupKeysym(&ev.xkey, 0);
                apphost_note_key((int)ks, false);
                break;
            }
            default:
                break;
            }
        }
        app.now = ms_now();
        apphost_tick(app.now);
        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(fd, &rs);
        struct timeval tv = {0, 50000};
        if (select(fd + 1, &rs, nullptr, nullptr, &tv) < 0) app.running = false;
    }
    XCloseDisplay(app.dpy);
    return 0;
}
