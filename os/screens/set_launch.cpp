// S8 "Запуск" — real boot mode file, live session facts, reboot/poweroff.
#include "graphite.h"
#include <dirent.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#include <fcntl.h>
#include <cerrno>
#include <sys/stat.h>

namespace {

bool hit(int x, int y, int rx, int ry, int rw, int rh) {
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string read_first(const char *path) {
    FILE *f = std::fopen(path, "rb");
    if (!f) return "";
    char line[128] = {0};
    char *r = std::fgets(line, sizeof(line), f);
    std::fclose(f);
    return r ? trim(line) : "";
}

std::string pids_named(const char *a, const char *b, const char *c = nullptr) {
    DIR *d = opendir("/proc");
    if (!d) return "";
    std::string out;
    struct dirent *e;
    while ((e = readdir(d)) != nullptr) {
        std::string nm = e->d_name;
        if (nm.empty() || nm[0] < '0' || nm[0] > '9') continue;
        std::string comm = read_first(("/proc/" + nm + "/comm").c_str());
        if (comm != a && comm != b && (!c || comm != c)) continue;
        if (!out.empty()) out += ",";
        out += nm;
    }
    closedir(d);
    return out;
}

std::string first_pid(const std::string &list) {
    size_t c = list.find(',');
    return c == std::string::npos ? list : list.substr(0, c);
}

std::string uptime_text() {
    FILE *f = std::fopen("/proc/uptime", "r");
    if (!f) return "нет данных";
    double sec = 0;
    if (std::fscanf(f, "%lf", &sec) != 1) sec = 0;
    std::fclose(f);
    long total = (long)sec;
    long d = total / 86400, h = (total % 86400) / 3600, m = (total % 3600) / 60;
    char buf[48];
    if (d) std::snprintf(buf, sizeof(buf), "%ld д %ld ч", d, h);
    else if (h) std::snprintf(buf, sizeof(buf), "%ld ч %ld мин", h, m);
    else std::snprintf(buf, sizeof(buf), "%ld мин", m);
    return buf;
}

int kv(Gfx &g, int y, const char *key, const std::string &val, bool muted = false) {
    g.hline(0, y, g.cv.w, theme.line2);
    g.text(24, y + 8, g.fit(key, 12, 150), 12, theme.dim);
    g.text(184, y + 5, g.fit(val, 16, 272), 16, muted ? theme.dim : theme.fg);
    return y + 44;
}

struct SetLaunch : ScreenView {
    bool nox = false;
    bool reboot_armed = false;
    std::string mode = "shell";
    std::string session = "оболочка · X :0";
    std::string procs = "X нет";
    std::string uptime = "нет данных";

    SetLaunch() { refresh(); }

    void on_show() override { refresh(); }

    void refresh() {
        mode = read_first("/etc/lgtest-mode");
        if (mode.empty()) mode = "shell";
        if (mode.size() > 16) mode.resize(16);
        nox = mode == "player" || mode == "nox";

        const char *dpy = std::getenv("DISPLAY");
        // Live session facts: the display this shell is talking to and the depth
        // the X connection actually reports (app.depth from DefaultDepth).
        session = (dpy && *dpy)
                      ? std::string("оболочка · X ") + dpy + " · " +
                            std::to_string(app.depth) + " bpp"
                      : "оболочка · X нет";

        std::string xp = pids_named("X", "Xorg", "Xvfb");
        std::string sp = pids_named("graphite-shell", "graphite-host");
        if (xp.empty() && sp.empty()) procs = "X и шелл не найдены";
        else {
            if (xp.empty()) procs = "X нет";
            else procs = "X " + first_pid(xp);
            if (!sp.empty()) procs += " · шелл " + first_pid(sp);
        }

        uptime = uptime_text();
    }

    const char *id() const override { return "set-launch"; }

    // What zz-mode.start will pick for this file value.
    std::string boot_text() const {
        if (mode == "desktop") return "рабочий стол · X";
        if (nox) return "плеер · без X";
        if (mode == "shell") return "оболочка · X";
        return mode;
    }

    void draw(Gfx &g) override {
        ui_bg(g);
        ui_header(g, "Запуск", "ПОСЛЕ ПЕРЕЗАГРУЗКИ", true);
        int y = 96;
        y = ui_section(g, y, "РЕЖИМ");

        g.rect(24, y + 8, 432, 80, theme.surf);
        g.text(40, y + 20, "! ПЕРЕКЛЮЧЕНИЕ НЕ РЕАЛИЗОВАНО", 11, theme.accent);
        g.text(40, y + 40, "Меняется только /etc/lgtest-mode — вручную:", 12,
               theme.dim);
        g.text(40, y + 58, "lgtest-mode shell | desktop | player", 12, theme.dim);
        y += 88;

        y = kv(g, y, "РЕЖИМ В ФАЙЛЕ", mode);
        y = kv(g, y, "ПРИ ЗАГРУЗКЕ", boot_text());
        y = kv(g, y, "СЕССИЯ", session);

        y = ui_section(g, y, "СОСТОЯНИЕ");
        y = kv(g, y, "PID", procs);
        y = kv(g, y, "UPTIME", uptime);
        y = kv(g, y, "ЕСЛИ X УПАЛ", "через 20 с плеер · свой выбор");
        // Device X configuration (xorg.conf.d/10-fbdev.conf: :0, Depth 16,
        // Rotate UD), not a live reading — the key says so, and the live display
        // and depth are in СЕССИЯ above.
        y = kv(g, y, "X · КОНФИГУРАЦИЯ", "X :0 · 16 bpp · Rotate UD");
        y = kv(g, y, "СЕССИЯ · СКРИПТ", "session-shell · X + fbpan-ng");
        y = kv(g, y, "ФАЙЛ", "/etc/lgtest-mode");

        g.text(24, y + 8, "Перезагрузка отключена: recovery не подтверждён.", 12, theme.dim);
        y += 56;

        g.rect(24, y + 8, 432, 48, theme.surf);
        g.text(240, y + 26, "ВЫКЛЮЧИТЬ…", 13, theme.fg, TF_CENTER | TF_BOLD);

        g.text(24, 781, "ЗАПУСК · /etc/lgtest-mode", 11, theme.dim);
        g.text(456, 781, "shell · desktop · player", 11, theme.dim, TF_RIGHT);
    }

    bool tap(int x, int y) override {
        if (hit(x, y, 24, 700, 432, 48)) {
            app.open("power");
            return true;
        }
        return false;
    }
};

} // namespace

ScreenView *make_set_launch() { return new SetLaunch(); }
