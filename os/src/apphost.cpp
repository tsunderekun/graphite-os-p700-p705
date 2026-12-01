// apphost — runs one foreign X11 application at a time as uid 10000 and hands
// it the content area. Windows are filtered (pid, size, type, viewable) so
// dillo/netsurf/GTK helper windows do not steal the slot. A task owns a list of
// windows: the main one plus up to kMaxWins-1 transient dialogs (Dillo "Open/
// Save", pcmanfm properties, yad). Dialogs are centred in the content area,
// stacked in acceptance order and get the keyboard focus; Esc/Back closes the
// focused window. Everything waits in apphost_tick(): draw() never blocks.
#include "graphite.h"
#include "apphost.h"
#include "osk.h"
#include "notify.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/XF86keysym.h>
#include <X11/extensions/XTest.h>

#include <cerrno>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <grp.h>
#include <string>
#include <vector>
#include <sys/select.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <ctime>
#include <unistd.h>

namespace {

void alog(const char *fmt, ...) {
    static int dbg = -1;
    if (dbg < 0) dbg = std::getenv("GRAPHITE_APPHOST_DEBUG") ? 1 : 0;
    if (!dbg) return;
    FILE *f = std::fopen("/tmp/apphost.log", "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(f, fmt, ap);
    va_end(ap);
    std::fputc('\n', f);
    std::fclose(f);
}

int on_xerror(Display *, XErrorEvent *e) {
    alog("X error code=%d req=%d", e->error_code, e->request_code);
    return 0;
}

const uid_t kUid = 10000;
const gid_t kGid = 10000;
const int kTop = 32;              // status bar
const int kContentH = 768;        // 800 - status bar
const int kKbContentH = 480;      // with the on-screen keyboard up
const int kMaxWins = 8;           // main + up to seven dialogs per task
const unsigned kLaunchTimeout = 15000;
const unsigned kBackWindow = 2500; // two Backs inside this window = close
const unsigned kProbeEvery = 500;

// One adopted top-level. Order in Task::wins is the acceptance order, i.e. the
// stack: the last accepted window is on top until focus moves elsewhere.
struct Win {
    Window w = 0;
    bool aux = false;          // false only for the main window
    unsigned seq = 0;
    bool mapped = true;        // was viewable when the task was suspended
    bool closing = false;      // WM_DELETE sent, waiting for the client
    unsigned close_at = 0;
    bool term = false, kill = false;
};

struct Task {
    pid_t pid = -1, pgid = -1; Window win = 0;   // win = main window
    char cmd[512] = {}; bool browser = false;
    unsigned launched = 0, last_probe = 0, close_at = 0;
    bool hidden = false, closing = false, term = false, kill = false;
    bool notified = false, explicit_close = false, timeout = false;
    unsigned episode = 0;
    std::vector<Win> wins;     // main first, then aux in acceptance order
    Window focus = 0;          // focused window of this task, 0 = none
    unsigned seq = 0;
};
Task tasks[2];
unsigned launch_episode[2] = {};
int fg = -1;
bool g_back_nav = false;
unsigned g_back_at = 0;
Window g_esc_win = 0;          // Esc pressed while this aux had focus

char g_dbus[256] = {0};
bool g_dbus_done = false;
pid_t g_helpers[4] = {-1, -1, -1, -1};
int g_nhelpers = 0;

int content_h() { return osk_visible() ? kKbContentH : kContentH; }
Task *foreground() { return fg >= 0 && fg < 2 && tasks[fg].pid > 0 ? &tasks[fg] : nullptr; }

void focus_shell();
void send_delete(Window w);

// ---------------------------------------------------------------- window table

int win_index(Task &t, Window w) {
    if (!w) return -1;
    for (size_t i = 0; i < t.wins.size(); i++)
        if (t.wins[i].w == w) return (int)i;
    return -1;
}

bool win_mapped(Window w) {
    if (!app.dpy || !w) return false;
    XWindowAttributes at;
    return XGetWindowAttributes(app.dpy, w, &at) && at.map_state == IsViewable;
}

// Index of the focused window: the tracked one if it still exists, otherwise
// the topmost mapped window of the task.
int focus_index(Task &t) {
    int i = win_index(t, t.focus);
    if (i >= 0) return i;
    for (int k = (int)t.wins.size() - 1; k >= 0; --k)
        if (win_mapped(t.wins[k].w)) return k;
    return -1;
}

void layout_main(Window w) {
    if (!app.dpy || !w) return;
    XMoveResizeWindow(app.dpy, w, 0, kTop, app.W, content_h());
}

// Dialogs: centred in the content area, never above the status bar and never
// larger than the area. A minimum size coming from WM_NORMAL_HINTS wins over
// the area clamp — a dialog that cannot shrink is shown whole, only its
// position is clamped.
void layout_aux(Window w) {
    if (!app.dpy || !w) return;
    XWindowAttributes at;
    if (!XGetWindowAttributes(app.dpy, w, &at)) return;
    const int cw = app.W > 0 ? app.W : 480;
    const int ch = content_h();
    int ww = at.width, wh = at.height;
    if (ww > cw) ww = cw;
    if (wh > ch) wh = ch;
    XSizeHints *hints = XAllocSizeHints();
    long supplied = 0;
    if (hints) {
        if (XGetWMNormalHints(app.dpy, w, hints, &supplied) &&
            (hints->flags & PMinSize)) {
            if (hints->min_width > ww) ww = hints->min_width;
            if (hints->min_height > wh) wh = hints->min_height;
        }
        XFree(hints);
    }
    int x = (cw - ww) / 2;
    int y = kTop + (ch - wh) / 2;
    if (x + ww > cw) x = cw - ww;
    if (x < 0) x = 0;
    if (y + wh > kTop + ch) y = kTop + ch - wh;
    if (y < kTop) y = kTop;
    if (at.x == x && at.y == y && at.width == ww && at.height == wh) return;
    XMoveResizeWindow(app.dpy, w, x, y, ww, wh);
    alog("layout aux win=0x%lx %dx%d+%d+%d", (unsigned long)w, ww, wh, x, y);
}

// Focus + raise inside a task. Only the foreground, visible task owns the X
// input focus; a background task just remembers its window.
void focus_win(Task &t, Window w) {
    if (!w) return;
    t.focus = w;
    if (!app.dpy || fg < 0 || &tasks[fg] != &t || t.hidden) return;
    XRaiseWindow(app.dpy, w);
    XSetInputFocus(app.dpy, w, RevertToPointerRoot, CurrentTime);
    XFlush(app.dpy);
    app.dirty = true;
}

// The focused window went away: focus the next stacked window of the task,
// falling back to main / the shell.
void focus_next(Task &t) {
    Window next = 0;
    for (int i = (int)t.wins.size() - 1; i >= 0; --i) {
        if (t.wins[i].w == t.focus) continue;
        if (win_mapped(t.wins[i].w)) { next = t.wins[i].w; break; }
    }
    if (!next) next = t.win;
    t.focus = next;
    if (!app.dpy || t.hidden) { app.dirty = true; return; }
    if (fg >= 0 && &tasks[fg] == &t) {
        if (next && win_mapped(next)) {
            XRaiseWindow(app.dpy, next);
            XSetInputFocus(app.dpy, next, RevertToPointerRoot, CurrentTime);
        } else {
            focus_shell();
        }
        XFlush(app.dpy);
    }
    app.dirty = true;
}

// Suspend: unmap every window of the task, remembering which ones were up.
void hide_task(Task &t) {
    if (!app.dpy) return;
    // Snapshot visibility only on the transition. Re-hiding a suspended task
    // must not overwrite its saved `mapped` state with the unmapped state.
    if (t.hidden) return;
    t.hidden = true;
    for (Win &win : t.wins) {
        if (win_mapped(win.w)) {
            win.mapped = true;
            XUnmapWindow(app.dpy, win.w);
        } else {
            win.mapped = false;
        }
    }
    XFlush(app.dpy);
}

// Resume (or switch to) a task: map/raise in the saved order, relayout, focus
// the remembered window (or the topmost mapped one).
void show_task(Task &t) {
    if (!app.dpy) return;
    t.hidden = false;
    for (Win &win : t.wins) {
        // The main window is the task's anchor and must always be restored.
        // Aux windows are restored only if they were visible at suspension.
        if (win.aux && !win.mapped) continue;
        XMapWindow(app.dpy, win.w);
        XRaiseWindow(app.dpy, win.w);
    }
    if (t.win) layout_main(t.win);
    for (Win &win : t.wins)
        if (win.aux && win.mapped) layout_aux(win.w);
    XSync(app.dpy, False);
    Window f = t.focus;
    if (!f || win_index(t, f) < 0 || !win_mapped(f)) {
        f = 0;
        for (int i = (int)t.wins.size() - 1; i >= 0; --i)
            if (win_mapped(t.wins[i].w)) { f = t.wins[i].w; break; }
    }
    t.focus = f;
    if (f) {
        XRaiseWindow(app.dpy, f);
        XSetInputFocus(app.dpy, f, RevertToPointerRoot, CurrentTime);
    }
    XFlush(app.dpy);
    app.dirty = true;
}

// Close one aux window with WM_DELETE only; never escalate to process signals.
bool close_aux(Task &t, Window w) {
    int i = win_index(t, w);
    if (i < 0 || !t.wins[i].aux) return false;
    Win &win = t.wins[i];
    if (!win.closing) {
        win.closing = true;
        win.close_at = app.now;
        alog("close aux win=0x%lx", (unsigned long)w);
    }
    send_delete(w);
    return true;
}

// ---------------------------------------------------------------- env

void ensure_runtime_dir() {
    ::mkdir("/run/user", 0755);
    if (::mkdir("/run/user/10000", 0700) != 0 && errno != EEXIST)
        alog("mkdir /run/user/10000 failed errno=%d", errno);
    if (::chown("/run/user/10000", kUid, kGid) != 0) { /* best effort */ }
    ::chmod("/run/user/10000", 0700);
}

bool read_dbus_file(char *out, size_t n) {
    int fd = ::open("/run/user/10000/dbus-graphite.address", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    struct stat fs;
    if (::fstat(fd, &fs) != 0 || !S_ISREG(fs.st_mode) || fs.st_uid != kUid ||
        (fs.st_mode & 0777) != 0600) { ::close(fd); return false; }
    FILE *f = ::fdopen(fd, "rb");
    if (!f) { ::close(fd); return false; }
    char b[512] = {0};
    bool got = std::fgets(b, sizeof b, f) != nullptr;
    std::fclose(f);
    if (!got) return false;
    size_t len = std::strlen(b);
    while (len && (b[len - 1] == '\n' || b[len - 1] == '\r' || b[len - 1] == ' '))
        b[--len] = 0;
    if (!len) return false;
    // A stale file must not be trusted: check the socket still exists.
    if (!std::strncmp(b, "unix:path=", 10)) {
        char path[256];
        const char *p = b + 10;
        size_t i = 0;
        while (p[i] && p[i] != ',' && i + 1 < sizeof path) { path[i] = p[i]; i++; }
        path[i] = 0;
        struct stat st;
        if (::stat(path, &st) != 0) return false;
    }
    std::snprintf(out, n, "%.*s", (int)(n ? n - 1 : 0), b);
    return true;
}

// One session bus for all GUI children. dbus-daemon must run as user, not root.
void start_dbus_session() {
    if (g_dbus_done) return;
    g_dbus_done = true;

    const char *env = std::getenv("DBUS_SESSION_BUS_ADDRESS");
    if (env && *env) {
        std::snprintf(g_dbus, sizeof g_dbus, "%s", env);
        return;
    }
    if (read_dbus_file(g_dbus, sizeof g_dbus)) {
        alog("dbus cached %s", g_dbus);
        return;
    }

    ensure_runtime_dir();
    std::remove("/run/user/10000/dbus-graphite.address");
    int fd[2];
    if (pipe(fd) != 0) { alog("dbus pipe failed"); return; }
    pid_t pid = fork();
    if (pid < 0) {
        close(fd[0]);
        close(fd[1]);
        alog("dbus fork failed");
        return;
    }
    if (pid == 0) {
        close(fd[0]);
        dup2(fd[1], STDOUT_FILENO);
        if (fd[1] != STDOUT_FILENO) close(fd[1]);
        if (::getuid() == 0 &&
            (setgroups(0, nullptr) != 0 || setgid(kGid) != 0 || setuid(kUid) != 0))
            _exit(127);
        if (unsetenv("LC_ALL") != 0 ||
            setenv("HOME", "/home/user", 1) != 0 ||
            setenv("XDG_RUNTIME_DIR", "/run/user/10000", 1) != 0)
            _exit(127);
        execlp("dbus-daemon", "dbus-daemon", "--session", "--fork",
               "--print-address=1", (char *)nullptr);
        _exit(127);
    }

    close(fd[1]);
    char buf[512] = {0};
    fd_set rs;
    FD_ZERO(&rs);
    FD_SET(fd[0], &rs);
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 700000;
    ssize_t got = 0;
    if (select(fd[0] + 1, &rs, nullptr, nullptr, &tv) > 0)
        got = read(fd[0], buf, sizeof buf - 1);
    close(fd[0]);

    if (got > 0) {
        buf[got] = 0;
        char *nl = std::strchr(buf, '\n');
        if (nl) *nl = 0;
        if (!std::strncmp(buf, "unix:", 5) || !std::strncmp(buf, "tcp:", 4)) {
            std::snprintf(g_dbus, sizeof g_dbus, "%.*s",
                          (int)sizeof g_dbus - 1, buf);
            int address_fd = ::open("/run/user/10000/dbus-graphite.address",
                                    O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
            if (address_fd >= 0 && ::fchown(address_fd, kUid, kGid) == 0 &&
                ::fchmod(address_fd, 0600) == 0) {
                FILE *f = ::fdopen(address_fd, "w");
                if (f) { std::fprintf(f, "%s\n", g_dbus); std::fclose(f); }
                else ::close(address_fd);
            } else if (address_fd >= 0) {
                ::close(address_fd);
                ::unlink("/run/user/10000/dbus-graphite.address");
            }
            alog("dbus started %s", g_dbus);
        } else {
            alog("dbus: odd address '%s'", buf);
        }
    } else {
        alog("dbus: no address");
    }

    // --fork leaves the daemon behind and the launcher exits on its own; reap
    // it from tick() so nothing here can block the UI.
    if (pid > 0 && g_nhelpers < 4) g_helpers[g_nhelpers++] = pid;
}

void reap_helpers() {
    for (int i = 0; i < g_nhelpers; i++) {
        if (g_helpers[i] <= 0) continue;
        int st = 0;
        pid_t w = waitpid(g_helpers[i], &st, WNOHANG);
        if (w == g_helpers[i] || w < 0) g_helpers[i] = -1;
    }
}

std::string argv_display(const std::vector<std::string> &argv) {
    std::string out;
    for (const std::string &arg : argv) {
        if (!out.empty()) out += ' ';
        out += arg;
    }
    return out;
}

bool argv_is_browser(const std::vector<std::string> &argv) {
    if (argv.empty()) return false;
    const char *p = argv[0].c_str();
    const char *base = std::strrchr(p, '/');
    base = base ? base + 1 : p;
    return !std::strcmp(base, "dillo") || !std::strcmp(base, "netsurf") ||
           !std::strcmp(base, "netsurf-gtk3");
}

// ---------------------------------------------------------------- shell glue

void grab_keys(bool on) {
    if (!app.dpy) return;
    Window root = DefaultRootWindow(app.dpy);
    KeyCode codes[] = {
        XKeysymToKeycode(app.dpy, XF86XK_Back),
        XKeysymToKeycode(app.dpy, XK_Home),
        XKeysymToKeycode(app.dpy, XF86XK_HomePage),
        XKeysymToKeycode(app.dpy, XF86XK_PowerOff),
    };
    for (KeyCode kc : codes) {
        if (!kc) continue;
        alog("grab kc=%d on=%d", (int)kc, on ? 1 : 0);
        if (on)
            XGrabKey(app.dpy, kc, AnyModifier, root, True,
                     GrabModeAsync, GrabModeAsync);
        else
            XUngrabKey(app.dpy, kc, AnyModifier, root);
    }
    XSync(app.dpy, False);
}

void focus_shell() {
    if (!app.dpy) return;
    XSetInputFocus(app.dpy, app.win, RevertToPointerRoot, CurrentTime);
    XFlush(app.dpy);
    app.dirty = true;
}

void select_other(int old) {
    fg = -1;
    for (int i = 0; i < 2; ++i) if (i != old && tasks[i].pid > 0 && !tasks[i].closing) { fg = i; break; }
    if (fg >= 0 && tasks[fg].win) {
        show_task(tasks[fg]);
    } else focus_shell();
    app.dirty = true;
}

void cleanup(int i) {
    Task &t = tasks[i];
    pid_t pid = t.pid;
    bool orphan = t.win != 0;
    t = Task{};
    if (fg == i) select_other(i);
    // Finish the process group so no descendant window is left on screen with
    // no task behind it.
    if (orphan && pid > 0) {
        if (kill(-pid, SIGTERM) != 0) kill(pid, SIGTERM);
    }
    if (osk_visible()) osk_hide();
    if (!apphost_any_task()) grab_keys(false);
}

void apphost_notify(int slot, unsigned episode, const char *kind,
                    const char *title, const char *text, int priority) {
    char key[32];
    std::snprintf(key, sizeof key, "%s:%d:%u", kind, slot, episode);
    NotifySpec spec{"apphost", key, title, text, (unsigned)std::time(nullptr), priority, false};
    notify_push(spec);
}

void apphost_notify_launch(int slot, unsigned episode, const char *reason) {
    char text[96];
    const char *cmd = tasks[slot].cmd;
    while (*cmd == ' ' || *cmd == '\t') ++cmd;
    std::snprintf(text, sizeof text, "%.64s — %s", cmd, reason);
    apphost_notify(slot, episode, "launch", "Не удалось запустить", text, N_HIGH);
}

void send_delete(Window w) {
    if (!app.dpy || !w) return;
    Atom prot = XInternAtom(app.dpy, "WM_PROTOCOLS", False);
    Atom del = XInternAtom(app.dpy, "WM_DELETE_WINDOW", False);
    XEvent ev;
    std::memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = w;
    ev.xclient.message_type = prot;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = (long)del;
    ev.xclient.data.l[1] = CurrentTime;
    XSendEvent(app.dpy, w, False, NoEventMask, &ev);
    XFlush(app.dpy);
}

// The child gets its own process group, so a shell wrapper cannot leave the
// real GUI process orphaned after SIGTERM.
void kill_app(Task &t, int sig) {
    if (t.pid <= 0) return;
    if (kill(-t.pgid, sig) != 0) kill(t.pid, sig);
}

// Alt+Left via XTest: dillo/netsurf navigate back in history like any page.
void send_alt_left(Window win) {
    if (!app.dpy || !win) return;
    KeyCode alt = XKeysymToKeycode(app.dpy, XK_Alt_L);
    KeyCode left = XKeysymToKeycode(app.dpy, XK_Left);
    if (!alt || !left) return;
    XSetInputFocus(app.dpy, win, RevertToPointerRoot, CurrentTime);
    XTestFakeKeyEvent(app.dpy, alt, True, CurrentTime);
    XTestFakeKeyEvent(app.dpy, left, True, CurrentTime);
    XTestFakeKeyEvent(app.dpy, left, False, CurrentTime);
    XTestFakeKeyEvent(app.dpy, alt, False, CurrentTime);
    XFlush(app.dpy);
    alog("back: Alt+Left win=0x%lx", (unsigned long)win);
}

// ---------------------------------------------------------------- filtering

// A launcher may still fork internally. A window belongs to the task when its
// _NET_WM_PID is the launcher pid or one of its descendants.
bool pid_is_ours(Task &task, pid_t p) {
    if (task.pid <= 0) return false;
    if (p == task.pid) return true;
    pid_t cur = p;
    for (int depth = 0; depth < 8 && cur > 1; depth++) {
        char path[64];
        std::snprintf(path, sizeof path, "/proc/%d/stat", (int)cur);
        FILE *f = std::fopen(path, "rb");
        if (!f) return false;
        char buf[512];
        bool got = std::fgets(buf, sizeof buf, f) != nullptr;
        std::fclose(f);
        if (!got) return false;
        char *rp = std::strrchr(buf, ')');
        if (!rp) return false;
        int ppid = 0;
        if (std::sscanf(rp + 2, "%*c %d", &ppid) != 1) return false;
        if (ppid == task.pid) return true;
        if (ppid <= 1 || ppid == cur) return false;
        cur = ppid;
    }
    return false;
}

bool pid_matches(Task &task, Window w) {
    Atom a = XInternAtom(app.dpy, "_NET_WM_PID", True);
    if (!a) return false;
    Atom type;
    int fmt = 0;
    unsigned long n = 0, after = 0;
    unsigned char *data = nullptr;
    bool ok = false;
    if (XGetWindowProperty(app.dpy, w, a, 0, 1, False, XA_CARDINAL,
                           &type, &fmt, &n, &after, &data) == Success && data) {
        if (n >= 1 && fmt == 32)
            ok = pid_is_ours(task, (pid_t)((long *)data)[0]);
        XFree(data);
    }
    return ok;
}

// Reads _NET_WM_WINDOW_TYPE and returns true when one of the atoms is in
// `wanted`. A missing property yields false.
bool window_type_is(Window w, const Atom *wanted, int count) {
    Atom a = XInternAtom(app.dpy, "_NET_WM_WINDOW_TYPE", True);
    if (!a) return false;
    Atom type;
    int fmt = 0;
    unsigned long n = 0, after = 0;
    unsigned char *data = nullptr;
    if (XGetWindowProperty(app.dpy, w, a, 0, 8, False, XA_ATOM,
                           &type, &fmt, &n, &after, &data) != Success || !data)
        return false;
    bool ok = false;
    if (n >= 1 && fmt == 32) {
        for (unsigned long i = 0; i < n && !ok; i++) {
            Atom t = ((Atom *)data)[i];
            for (int k = 0; k < count; k++)
                if (t == wanted[k]) { ok = true; break; }
        }
    }
    XFree(data);
    return ok;
}

bool window_type_ok(Window w) {
    Atom a = XInternAtom(app.dpy, "_NET_WM_WINDOW_TYPE", True);
    if (!a) return true;
    Atom type;
    int fmt = 0;
    unsigned long n = 0, after = 0;
    unsigned char *data = nullptr;
    if (XGetWindowProperty(app.dpy, w, a, 0, 8, False, XA_ATOM,
                           &type, &fmt, &n, &after, &data) != Success || !data)
        return true;
    bool ok = true;
    if (n >= 1 && fmt == 32) {
        Atom kinds[2] = {
            XInternAtom(app.dpy, "_NET_WM_WINDOW_TYPE_NORMAL", False),
            XInternAtom(app.dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False),
        };
        ok = false;
        for (unsigned long i = 0; i < n; i++) {
            Atom t = ((Atom *)data)[i];
            if (t == kinds[0] || t == kinds[1]) ok = true;
        }
    }
    XFree(data);
    return ok;
}

// Aux windows may be dialogs/utilities even without WM_TRANSIENT_FOR.
bool window_type_aux_ok(Window w) {
    Atom kinds[2] = {
        XInternAtom(app.dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False),
        XInternAtom(app.dpy, "_NET_WM_WINDOW_TYPE_UTILITY", False),
    };
    return window_type_is(w, kinds, 2);
}

bool is_toplevel(Window w) {
    Window root_ret = 0, parent = 0, *kids = nullptr;
    unsigned n = 0;
    bool ok = false;
    if (XQueryTree(app.dpy, w, &root_ret, &parent, &kids, &n)) {
        ok = parent == DefaultRootWindow(app.dpy);
        if (kids) XFree(kids);
    }
    return ok;
}

// WM_TRANSIENT_FOR points at a window this task already owns: the usual
// Dillo/pcmanfm/yad dialog.
bool transient_for_task(Task &task, Window w) {
    Window prop = 0;
    if (!XGetTransientForHint(app.dpy, w, &prop) || !prop) return false;
    return win_index(task, prop) >= 0;
}

// The gate every candidate window has to pass. The first one becomes main;
// later ones are aux dialogs (transient or DIALOG/UTILITY, 80x60 floor).
bool try_adopt(Task &task, Window w) {
    if (task.pid <= 0 || task.closing || !app.dpy) return false;
    if (w == 0 || w == app.win) return false;
    if (win_index(task, w) >= 0) return false;
    if ((int)task.wins.size() >= kMaxWins) return false;

    XWindowAttributes at;
    if (!XGetWindowAttributes(app.dpy, w, &at)) return false;
    // override_redirect windows (menus, tooltips) draw above everything on
    // their own; they never need a slot and must not take focus.
    if (at.override_redirect || at.map_state != IsViewable) return false;
    if (at.c_class != InputOutput) return false;
    if (!is_toplevel(w)) return false;
    if (!pid_matches(task, w)) return false;

    const bool is_main = task.win == 0;
    if (is_main) {
        if (at.width < 200 || at.height < 150) return false;
        if (!window_type_ok(w)) return false;
    } else {
        if (at.width < 80 || at.height < 60) return false;
        if (!transient_for_task(task, w) && !window_type_aux_ok(w)) return false;
    }

    Win win;
    win.w = w;
    win.aux = !is_main;
    win.seq = task.seq++;
    task.wins.push_back(win);
    if (is_main) task.win = w;
    alog("adopt%s win=0x%lx %dx%d", is_main ? "" : " aux",
         (unsigned long)w, at.width, at.height);

    if (is_main) layout_main(w); else layout_aux(w);

    // A background or suspended task must not put a new window on screen.
    if (fg < 0 || &tasks[fg] != &task || task.hidden) {
        task.wins.back().mapped = true;
        XUnmapWindow(app.dpy, w);
        XFlush(app.dpy);
        return true;
    }
    focus_win(task, w);
    app.dirty = true;
    return true;
}

// Late helper resize (a client mapping 1x1 and then asking for its real size)
// and windows mapped before the shell saw MapNotify: walk root children. Also
// picks up dialogs that were mapped in a busy moment.
void probe_windows(Task &task) {
    if (!app.dpy || task.pid <= 0 || task.closing) return;
    if ((int)task.wins.size() >= kMaxWins) return;
    Window root_ret = 0, parent = 0, *kids = nullptr;
    unsigned n = 0;
    Window root = DefaultRootWindow(app.dpy);
    if (!XQueryTree(app.dpy, root, &root_ret, &parent, &kids, &n)) return;
    for (unsigned i = 0; i < n && (int)task.wins.size() < kMaxWins; i++) {
        if (kids[i] == app.win) continue;
        try_adopt(task, kids[i]);
    }
    if (kids) XFree(kids);
}

} // namespace

// ---------------------------------------------------------------- public

static bool launch_argv(const std::vector<std::string> &args) {
    if (!app.dpy || args.empty() || args.size() > 64) return false;
    for (const std::string &arg : args) if (arg.empty() || arg.size() > 4096) return false;
    const std::string display = argv_display(args);
    for (int i = 0; i < 2; ++i) if (tasks[i].pid > 0 && !std::strcmp(tasks[i].cmd, display.c_str())) return apphost_resume_task(i);
    int slot = tasks[0].pid <= 0 ? 0 : tasks[1].pid <= 0 ? 1 : -1;
    if (slot < 0) { app.toast("Две задачи уже открыты"); return false; }
    FILE *mf = std::fopen("/proc/meminfo", "r");
    if (mf) { unsigned long free_kb=0, buffers=0, cached=0; char line[256]; while (std::fgets(line,sizeof line,mf)) { if (std::sscanf(line,"MemFree: %lu",&free_kb)==1) continue; if (std::sscanf(line,"Buffers: %lu",&buffers)==1) continue; if (std::sscanf(line,"Cached: %lu",&cached)==1) continue; } std::fclose(mf); if (geteuid()==0 && free_kb+buffers+cached < 50UL*1024) { app.toast("Недостаточно памяти"); return false; } }

    ensure_runtime_dir();
    start_dbus_session();
    Task &t = tasks[slot];
    t = Task{};
    std::snprintf(t.cmd, sizeof t.cmd, "%s", display.c_str());
    t.episode = launch_episode[slot] + 1;
    t.browser = argv_is_browser(args);
    g_back_nav = false;

    pid_t pid = fork();
    if (pid < 0) { apphost_notify_launch(slot, t.episode, "ошибка fork"); app.toast("Не удалось запустить"); t = Task{}; return false; }
    if (pid == 0) {
        setpgid(0, 0);
        if (::setpgid(0, 0) != 0) _exit(127);
        if (::getuid() == 0 && setgroups(0, nullptr) != 0) _exit(127);
        // Validate the authority while still privileged; the resulting path is
        // inherited by the uid-10000 GUI client. An unset value keeps Xvfb
        // host previews working without authentication.
        const char *xauth = std::getenv("XAUTHORITY");
        if (xauth && *xauth) {
            int authfd = open(xauth, O_RDONLY | O_CLOEXEC);
            struct stat authst;
            if (authfd < 0 || fstat(authfd, &authst) != 0 || !S_ISREG(authst.st_mode)) {
                if (authfd >= 0) close(authfd);
                _exit(126);
            }
            close(authfd);
        }
        if (::getuid() == 0 && (setgid(kGid) != 0 || setuid(kUid) != 0)) _exit(127);
        if (geteuid() != kUid || getegid() != kGid) _exit(127);

        const char *disp = DisplayString(app.dpy);
        if (!disp || !*disp) disp = ":0";
        if (setenv("DISPLAY", disp, 1) != 0) _exit(127);
        if (unsetenv("LC_ALL") != 0 ||
            (xauth && *xauth && setenv("XAUTHORITY", xauth, 1) != 0) ||
            setenv("HOME", "/home/user", 1) != 0 || setenv("USER", "user", 1) != 0 ||
            setenv("LOGNAME", "user", 1) != 0 || setenv("PATH", "/usr/local/bin:/usr/bin:/bin", 1) != 0 ||
            setenv("XDG_RUNTIME_DIR", "/run/user/10000", 1) != 0 ||
            setenv("GTK_CSD", "0", 1) != 0 || setenv("NO_AT_BRIDGE", "1", 1) != 0 ||
            setenv("XMODIFIERS", "@im=none", 1) != 0 ||
            (g_dbus[0] ? setenv("DBUS_SESSION_BUS_ADDRESS", g_dbus, 1) : unsetenv("DBUS_SESSION_BUS_ADDRESS")) != 0)
            _exit(127);

        std::vector<char *> child_argv;
        child_argv.reserve(args.size() + 1);
        for (const std::string &arg : args)
            child_argv.push_back(const_cast<char *>(arg.c_str()));
        child_argv.push_back(nullptr);
        execvp(child_argv[0], child_argv.data());
        _exit(127);
    }

    launch_episode[slot] = t.episode;
    t.pid = pid; t.pgid = pid;
    setpgid(pid, pid);   // race-free: the child does this too
    t.launched = app.now; t.last_probe = app.now; t.win = 0; t.closing = false;
    for (int i=0;i<2;i++) if(i!=slot && tasks[i].pid>0) hide_task(tasks[i]);
    fg = slot;
    XSetErrorHandler(on_xerror);
    alog("launch pid=%d cmd='%s'", (int)pid, t.cmd);
    grab_keys(true);
    app.dirty = true;
    return true;
}

bool apphost_launch_argv(const char *const argv[]) {
    if (!argv || !argv[0] || !*argv[0]) return false;
    std::vector<std::string> args;
    for (size_t i = 0; argv[i] && i < 64; ++i) args.emplace_back(argv[i]);
    if (args.empty() || (args.size() == 64 && argv[63] != nullptr)) return false;
    return launch_argv(args);
}

bool apphost_launch(const char *command) {
    // This compatibility API is intentionally a closed list. It is used only
    // by built-in browser/terminal screens; .desktop and file paths must never
    // reach this function.
    if (!command) return false;
    static const char *const xterm[] = {"xterm", "-title", "graphite", "-fa",
        "DejaVu Sans Mono", "-fs", "11", "-bg", "#101419", "-fg",
        "#efebef", "-cr", "#3fc8d0", "-ls", nullptr};
    if (!std::strcmp(command, "dillo -g 480x768+0+32")) {
        const char *const a[] = {"dillo", "-g", "480x768+0+32", nullptr};
        return apphost_launch_argv(a);
    }
    if (!std::strcmp(command, "xterm -title graphite -fa 'DejaVu Sans Mono' -fs 11 -bg '#101419' -fg '#efebef' -cr '#3fc8d0' -ls"))
        return apphost_launch_argv(xterm);
    return false;
}

bool apphost_active() { return foreground() != nullptr; }
bool apphost_any_task() { return tasks[0].pid > 0 || tasks[1].pid > 0; }

int apphost_task_count() { return (tasks[0].pid > 0) + (tasks[1].pid > 0); }

bool apphost_task_info(int index, char *title, unsigned title_size,
                       char *command, unsigned command_size,
                       bool *foreground, bool *closing) {
    if (index < 0 || index >= 2 || tasks[index].pid <= 0) return false;
    Task &t=tasks[index];
    // A friendly label first, the raw command as the second line: "-g 480x768"
    // is not something to show as an app name.
    const char *label = t.cmd;
    if (std::strstr(t.cmd, "dillo")) label = "Браузер · dillo";
    else if (std::strstr(t.cmd, "netsurf")) label = "Браузер · netsurf";
    else if (std::strstr(t.cmd, "xterm")) label = "Терминал · xterm";
    if (title && title_size) std::snprintf(title, title_size, "%s", label);
    if (command && command_size) std::snprintf(command, command_size, "%s", t.cmd);
    if (foreground) *foreground = index == fg;
    if (closing) *closing = t.closing;
    return true;
}

bool apphost_close_task(int index) {
    if (index < 0 || index >= 2 || tasks[index].pid <= 0) return false;
    Task &t=tasks[index]; t.closing=true; t.explicit_close=true; t.close_at=app.now; t.term=t.kill=false;
    if (t.wins.empty()) {
        if (t.win) send_delete(t.win);
    } else {
        for (Win &win : t.wins) send_delete(win.w);
    }
    if (fg==index) select_other(index);
    app.dirty=true; return true;
}

bool apphost_has_window() { Task *t=foreground(); return t && t->win; }

bool apphost_window_visible() {
    Task *t=foreground(); if (!t || !t->win || !app.dpy) return false;
    return win_mapped(t->win);
}

bool apphost_launching() {
    Task *t=foreground(); if (!t || t->win || t->closing) return false;
    return app.now - t->launched <= kLaunchTimeout;
}

const char *apphost_command() { Task *t=foreground(); return t ? t->cmd : ""; }

bool apphost_is_browser() { Task *t=foreground(); return t && t->browser; }

// Back policy: a dialog with focus is closed (the WM_DELETE route). For a
// browser one Alt+Left navigates; a second Back within a couple of seconds
// falls through to apphost_close(), which the caller does.
bool apphost_back() {
    Task *t=foreground(); if (!t || !t->win) return false;
    int fi = focus_index(*t);
    if (fi >= 0 && t->wins[fi].aux && close_aux(*t, t->wins[fi].w)) return true;
    if (!t->browser) return false;
    if (g_back_nav && app.now - g_back_at <= kBackWindow) {
        g_back_nav = false;
        return false;
    }
    send_alt_left(t->win);
    g_back_nav = true;
    g_back_at = app.now;
    return true;
}

// Esc arrives here only while the shell owns the keyboard; remember which aux
// window was focused so tick() can close it even if the caller does not.
void apphost_note_key(int ksym, bool down) {
    alog("key ks=0x%x %s active=%d", ksym, down ? "down" : "up", apphost_active() ? 1 : 0);
    if (down && ksym == XK_Escape) {
        Task *t = foreground();
        int fi = t ? focus_index(*t) : -1;
        g_esc_win = (fi >= 0 && t->wins[fi].aux) ? t->wins[fi].w : 0;
    }
}

bool apphost_on_map(unsigned long window) {
    if (!app.dpy) return false;
    Window w = (Window)window;
    if (w == app.win) return false;
    for (int i = 0; i < 2; i++) {
        Task &t = tasks[i];
        if (t.pid <= 0) continue;
        int idx = win_index(t, w);
        if (idx < 0) continue;
        Win &win = t.wins[idx];
        win.mapped = true;
        // A remap starts a fresh aux-window lifecycle; do not let an old
        // WM_DELETE request remain latched to this XID.
        win.closing = false;
        win.close_at = 0;
        win.term = win.kill = false;
        if (win.aux) layout_aux(w); else layout_main(w);
        if (fg >= 0 && &tasks[fg] == &t && !t.hidden) focus_win(t, w);
        else { XUnmapWindow(app.dpy, w); t.hidden = true; XFlush(app.dpy); }
        return true;
    }
    for (int i=0;i<2;i++) if (tasks[i].pid>0 && try_adopt(tasks[i], w)) return true;
    return false;
}

void apphost_on_destroy(unsigned long window) {
    Window w = (Window)window;
    if (g_esc_win == w) g_esc_win = 0;
    for (int i = 0; i < 2; i++) {
        Task &t = tasks[i];
        int idx = win_index(t, w);
        if (idx < 0) continue;
        const bool was_main = !t.wins[idx].aux;
        const bool was_focus = t.focus == w;
        t.wins.erase(t.wins.begin() + idx);
        if (was_main) {
            // Main is gone: the task is over as a visible slot. Drop the
            // dialogs with it so nothing is left floating above the shell.
            t.win = 0;
            t.focus = 0;
            t.hidden = true;
            for (Win &win : t.wins) XUnmapWindow(app.dpy, win.w);
            t.wins.clear();
            if (fg == i) select_other(i);
            app.dirty = true;
        } else {
            if (was_focus || !t.focus) focus_next(t);
            if (fg == i) app.dirty = true;
        }
        return;
    }
}

void apphost_on_unmap(unsigned long window) {
    Window w = (Window)window;
    if (w == app.win) return;
    for (int i = 0; i < 2; i++) {
        Task &t = tasks[i];
        int idx = win_index(t, w);
        if (idx < 0) continue;
        // Our own suspend unmapped it: keep the resume bookkeeping intact.
        if (t.hidden) return;
        Win &win = t.wins[idx];
        if (win.aux) {
            // Withdrawn dialogs are locally closed. Reset before a possible
            // MapNotify for the same XID; no process signal is appropriate.
            win.closing = false;
            win.close_at = 0;
            win.term = win.kill = false;
        }
        win.mapped = false;
        if (!win.aux) {
            t.hidden = true;
            if (fg == i) focus_shell();
            app.dirty = true;
        } else {
            // The focused dialog went away (its own "Cancel", or our close):
            // move focus to the next window of the task, else main.
            if (t.focus == w) focus_next(t);
            if (fg == i) app.dirty = true;
        }
        return;
    }
}

void apphost_set_content_height(int h) {
    Task *t=foreground(); if (!t || !app.dpy) return;
    if (t->win) XMoveResizeWindow(app.dpy, t->win, 0, kTop, app.W, h);
    for (Win &win : t->wins)
        if (win.aux && win_mapped(win.w)) layout_aux(win.w);
    XFlush(app.dpy);
}

void apphost_focus_app() {
    apphost_resume();
}

bool apphost_suspend() {
    Task *t=foreground(); if (!t || !t->win || !app.dpy) return false;
    if (osk_visible()) osk_hide();
    if (!win_mapped(t->win)) {
        XWindowAttributes at;
        if (!XGetWindowAttributes(app.dpy, t->win, &at)) {
            t->win = 0;
            t->wins.clear();
            t->focus = 0;
            t->hidden = true;
            focus_shell();
            app.dirty = true;
            return false;
        }
    }
    hide_task(*t);
    focus_shell();
    app.dirty = true;
    return true;
}

bool apphost_resume_task(int i) {
    if (i<0 || i>=2 || tasks[i].pid<=0 || !tasks[i].win || !app.dpy || tasks[i].closing) return false;
    Task &t=tasks[i];
    XWindowAttributes at;
    if (!XGetWindowAttributes(app.dpy, t.win, &at)) {
        // The client disappeared without a DestroyNotify we observed (or the
        // XID went stale). Never issue map/focus requests against it again.
        t.win = 0;
        t.wins.clear();
        t.focus = 0;
        t.hidden = true;
        focus_shell();
        app.dirty = true;
        return false;
    }
    for(int j=0;j<2;j++) if(j!=i && tasks[j].pid>0) hide_task(tasks[j]);
    fg=i;
    show_task(t);
    return true;
}

bool apphost_resume() { return fg>=0 && apphost_resume_task(fg); }

void apphost_close() {
    Task *t=foreground(); if (!t) return;
    // Esc closes the focused dialog, not the whole application. Main focused
    // (or nothing else): the task closes as before.
    int fi = focus_index(*t);
    if (fi >= 0 && t->wins[fi].aux && close_aux(*t, t->wins[fi].w)) {
        app.dirty = true;
        return;
    }
    alog("close pid=%d win=0x%lx", (int)t->pid, (unsigned long)t->win);
    t->closing = true;
    t->explicit_close = true;
    t->close_at = app.now;
    g_back_nav = false;
    if (t->win) send_delete(t->win);
    if (fg >= 0) select_other(fg);
    app.dirty = true;   // drop the launch overlay / clearing state at once
}

void apphost_tick(unsigned now) {
    reap_helpers();
    // Esc seen by apphost_note_key while a dialog had focus.
    if (g_esc_win) {
        Window w = g_esc_win;
        g_esc_win = 0;
        for (int i = 0; i < 2; i++) {
            int idx = win_index(tasks[i], w);
            if (idx >= 0 && tasks[i].wins[idx].aux && !tasks[i].wins[idx].closing)
                close_aux(tasks[i], w);
        }
    }
    for(int i=0;i<2;i++) { Task &t=tasks[i]; if(t.pid<=0) continue;
        // A dialog belongs to the task for display/focus, not process lifetime.
        // Retry WM_DELETE to that XID; only task.closing below may signal pgid.
        for (Win &win : t.wins) {
            if (!win.closing) continue;
            if (!win_mapped(win.w)) {
                win.closing = false;
                win.close_at = 0;
                win.term = win.kill = false;
                continue;
            }
            if (now - win.close_at > 800) {
                win.close_at = now;
                alog("aux retry WM_DELETE win=0x%lx", (unsigned long)win.w);
                send_delete(win.w);
            }
        }
        int st=0; pid_t r=waitpid(t.pid,&st,WNOHANG); if(r==t.pid || (r<0 && errno==ECHILD)) {
            alog("exited pid=%d st=%d",(int)t.pid,st);
            if (r == t.pid && !t.notified && !t.explicit_close && !t.timeout) {
                if (WIFEXITED(st) && (WEXITSTATUS(st) == 126 || WEXITSTATUS(st) == 127)) {
                    char reason[48]; std::snprintf(reason, sizeof reason, "завершился с кодом %d", WEXITSTATUS(st));
                    apphost_notify_launch(i, t.episode, reason); t.notified = true;
                } else if ((WIFEXITED(st) && WEXITSTATUS(st) != 0) || WIFSIGNALED(st)) {
                    bool was_foreground = fg == i && !t.hidden;
                    if (!was_foreground) {
                        char text[64];
                        if (WIFSIGNALED(st)) std::snprintf(text, sizeof text, "убит сигналом %d", WTERMSIG(st));
                        else std::snprintf(text, sizeof text, "завершился с кодом %d", WEXITSTATUS(st));
                        apphost_notify(i, t.episode, "exit", "Задача завершилась", text, N_NORMAL);
                        t.notified = true;
                    }
                }
            }
            cleanup(i); continue;
        }
        if(!t.closing && (int)t.wins.size()<kMaxWins &&
           (t.win || now-t.launched<kLaunchTimeout) && now-t.last_probe>=kProbeEvery) {
            t.last_probe=now; probe_windows(t);
        }
        if(!t.win && now-t.launched>kLaunchTimeout && !t.closing) { if (!t.notified) { apphost_notify(i, t.episode, "launch", "Не удалось запустить", "нет окна за 15 с", N_HIGH); t.notified=true; } t.timeout=true; if(fg==i) app.toast("Приложение не открылось"); t.closing=true; t.close_at=now; }
        if(t.closing && !t.term && now-t.close_at>800) { t.term=true; kill_app(t,SIGTERM); }
        if(t.closing && !t.kill && now-t.close_at>2500) { t.kill=true; kill_app(t,SIGKILL); }
    }
}
