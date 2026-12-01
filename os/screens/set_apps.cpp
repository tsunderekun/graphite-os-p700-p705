// S7 "Приложения" — the same .desktop catalog the launcher uses (src/desktop.cpp),
// so this screen and the app list can never disagree. Read-only by design:
// launch and pin live on the home launcher.
#include "graphite.h"
#include "pins.h"
#include "desktop.h"
#include "catalog.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

// First word of a launch line, path stripped: "dillo" for "/usr/bin/dillo %u".
std::string exec_base(const std::string &cmd) {
    std::string s = cmd;
    if (s.compare(0, 9, "xterm -e ") == 0) s = s.substr(9);
    size_t sp = s.find(' ');
    if (sp != std::string::npos) s = s.substr(0, sp);
    size_t slash = s.find_last_of('/');
    if (slash != std::string::npos) s = s.substr(slash + 1);
    return s;
}

struct AppItem {
    std::string name, exec, glyph;
};

std::string mem_text() {
    FILE *f = std::fopen("/proc/meminfo", "r");
    if (!f) return "нет /proc/meminfo";
    // This kernel (3.4) has no MemAvailable, so fall back to the same
    // Free+Buffers+Cached estimate the apphost admission check uses.
    unsigned long long total = 0, avail = 0, free_kb = 0, buffers = 0, cached = 0;
    char line[256];
    while (std::fgets(line, sizeof(line), f)) {
        unsigned long long v = 0;
        if (std::sscanf(line, "MemTotal: %llu kB", &v) == 1) total = v;
        else if (std::sscanf(line, "MemAvailable: %llu kB", &v) == 1) avail = v;
        else if (std::sscanf(line, "MemFree: %llu kB", &v) == 1) free_kb = v;
        else if (std::sscanf(line, "Buffers: %llu kB", &v) == 1) buffers = v;
        else if (std::sscanf(line, "Cached: %llu kB", &v) == 1) cached = v;
    }
    std::fclose(f);
    if (!total) return "нет данных";
    if (!avail) avail = free_kb + buffers + cached;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%llu / %llu МБ свободно",
                  avail / 1024ULL, total / 1024ULL);
    return buf;
}

std::string plural_apps(size_t n) {
    size_t m10 = n % 10, m100 = n % 100;
    if (m10 == 1 && m100 != 11) return "ПРИЛОЖЕНИЕ";
    if (m10 >= 2 && m10 <= 4 && (m100 < 12 || m100 > 14)) return "ПРИЛОЖЕНИЯ";
    return "ПРИЛОЖЕНИЙ";
}

struct SetApps : ScreenView {
    std::vector<AppItem> items;
    size_t total = 0;
    int row0 = 110;
    static constexpr size_t kMaxRows = 10;

    SetApps() { scan(); }

    void on_show() override { scan(); }

    void scan() {
        desktop::Catalog &c = desktop::catalog();
        c.refresh();
        const std::vector<DesktopApp> &apps = c.apps();
        total = apps.size();
        items.clear();
        for (size_t i = 0; i < apps.size() && i < kMaxRows; i++) {
            AppItem it;
            it.name = apps[i].name;
            it.exec = apps[i].exec;
            it.glyph = app_glyph(apps[i]);
            items.push_back(it);
        }
    }

    const char *id() const override { return "set-apps"; }

    void draw(Gfx &g) override {
        ui_bg(g);
        // Read-only by design: launch and pin live on the home launcher.
        std::string sub = std::to_string((long long)total) + " " + plural_apps(total) +
                          " · запуск с Главного";
        ui_header(g, "Каталог приложений", sub.c_str(), true);
        int y = 96;
        ui_section(g, y, "ВСЕ");
        std::string cnt = std::to_string((long long)items.size());
        if (total > items.size()) cnt += "/" + std::to_string((long long)total);
        g.text(456, y + 12, cnt, 11, theme.dim, TF_RIGHT);
        y += 28;

        for (size_t i = 0; i < items.size(); i++) {
            const AppItem &a = items[i];
            g.hline(0, y, g.cv.w, theme.line2);
            app_icon(g, a.glyph, a.name, 24, y + 16, 24, theme.fg);
            g.text(60, y + 7, g.fit(a.name, 16, 330), 16, theme.fg);
            std::string meta = exec_base(a.exec) + " · .desktop";
            g.text(60, y + 29, g.fit(meta, 12, 330), 12, theme.dim);
            y += 56;
        }

        if (items.empty()) {
            g.text(24, y + 7, "нет .desktop в /usr/share/applications", 16,
                   theme.dim);
            y += 56;
        }

        y += 8;
        // Home draws the live player tile plus at most kMaxTiles app tiles, so
        // the pin count must come from the store's tile counter, not the file
        // size: a player pin would otherwise read "7" at 6/6 (P2-05).
        int pin = gpins::tile_count();
        std::string pl = std::to_string(pin) + "/" +
                         std::to_string(gpins::kMaxTiles) +
                         " закреплено на Пуске";
        g.hline(0, y, g.cv.w, theme.line2);
        g.text(24, y + 7, pl, 16, theme.fg);
        g.text(24, y + 29, "pins · плитки Пуска, плеер отдельно", 12,
               theme.dim);
        y += 56;

        g.hline(0, y, g.cv.w, theme.line2);
        g.text(24, y + 11, "ПАМЯТЬ", 11, theme.dim);
        g.text(172, y + 7, g.fit(mem_text(), 15, 284), 15, theme.fg);
        y += 44;

        if (y + 24 <= 770)
            g.text(24, y + 6, "список установленных · запуск — Главный экран → Приложения",
                   11, theme.dim);

        g.text(24, 781, "КАТАЛОГ · .DESKTOP", 11, theme.dim);
        g.text(456, 781, "только чтение", 11, theme.dim, TF_RIGHT);
    }

    bool tap(int x, int y) override {
        (void)x; (void)y;
        return false;
    }
};

} // namespace

ScreenView *make_set_apps() { return new SetApps(); }
