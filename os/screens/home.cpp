// home — pinned tiles. The first tile is the live now-playing tile; its text
// comes from the shared MPD client and is refreshed once a second. File-system
// counters (free space, processes, notes) are refreshed every 10 s, never in
// draw().
#include "graphite.h"
#include "mpd.h"
#include "pins.h"
#include "apphost.h"
#include "catalog.h"
#include "format.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <vector>

// Display label for an accent id, from the accent table in src/theme.cpp (same
// ids theme_set() accepts). Declared here because graphite.h is shared.
const char *accent_label(const char *id);

namespace {

bool hit(int x, int y, int rx, int ry, int rw, int rh) {
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

std::string home_dir() {
    const char *h = std::getenv("HOME");
    return (h && h[0] == '/') ? std::string(h) : std::string("/home/user");
}

// "21,7" — one decimal, Russian comma.
std::string one_decimal(double v) {
    char b[48];
    std::snprintf(b, sizeof b, "%.1f", v);
    std::string s(b);
    for (char &c : s) if (c == '.') c = ',';
    return s;
}

// Free space on the SD card, falling back to the root file system.
std::string free_text() {
    const char *paths[] = {"/media/sd", "/"};
    for (const char *p : paths) {
        struct statvfs st;
        if (statvfs(p, &st) != 0 || st.f_blocks == 0 || st.f_frsize == 0)
            continue;
        double bytes = (double)st.f_bavail * (double)st.f_frsize;
        double gb = bytes / (1024.0 * 1024.0 * 1024.0);
        if (gb >= 1.0) return one_decimal(gb) + " ГБ свободно";
        double mb = bytes / (1024.0 * 1024.0);
        char b[48];
        std::snprintf(b, sizeof b, "%.0f МБ свободно", mb);
        std::string s(b);
        for (char &c : s) if (c == '.') c = ',';
        return s;
    }
    return "—";
}

bool numeric_name(const char *s) {
    if (!s || !*s) return false;
    for (const char *p = s; *p; p++)
        if (*p < '0' || *p > '9') return false;
    return true;
}

std::string proc_text() {
    DIR *d = opendir("/proc");
    if (!d) return "—";
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != nullptr)
        if (numeric_name(e->d_name)) n++;
    closedir(d);
    return ru_count(n, "процесс", "процесса", "процессов");
}

// -1 when the directory cannot be read.
int count_txt(const std::string &dir) {
    DIR *d = opendir(dir.c_str());
    if (!d) return -1;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != nullptr) {
        const char *nm = e->d_name;
        size_t len = std::strlen(nm);
        if (len <= 4 || std::strcmp(nm + len - 4, ".txt") != 0) continue;
        std::string full = dir;
        if (full.empty() || full.back() != '/') full += '/';
        full += nm;
        struct stat st;
        if (stat(full.c_str(), &st) == 0 && S_ISREG(st.st_mode)) n++;
    }
    closedir(d);
    return n;
}

std::string notes_text() {
    const std::string dirs[] = {home_dir() + "/.config/graphite",
                                "/media/sd/Notes"};
    int total = 0;
    bool seen = false;
    for (const std::string &d : dirs) {
        int n = count_txt(d);
        if (n >= 0) {
            seen = true;
            total += n;
        }
    }
    if (!seen) return "—";
    int n = total % 100;
    const char *word = "заметок";
    if (n < 11 || n > 14) {
        if (n % 10 == 1) word = "заметка";
        else if (n % 10 >= 2 && n % 10 <= 4) word = "заметки";
    }
    return std::to_string(total) + " " + word;
}

// Label comes from the accent table in src/theme.cpp; an unknown or retired
// value falls back to the default accent.
std::string accent_text() {
    const std::string a = cfg.get("accent", "");
    const char *nm = a.empty() ? "" : accent_label(a.c_str());
    return (nm && *nm) ? nm : "Бирюза";
}

std::string base_name(const std::string &path) {
    if (path.empty()) return "";
    size_t slash = path.find_last_of('/');
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) name = name.substr(0, dot);
    return name;
}

std::string fmt_time(double seconds) {
    int sec = (int)(seconds + 0.5);
    if (sec < 0) sec = 0;
    int h = sec / 3600;
    int m = (sec / 60) % 60;
    int s = sec % 60;
    char b[32];
    if (h > 0)
        std::snprintf(b, sizeof b, "%d:%02d:%02d", h, m, s);
    else
        std::snprintf(b, sizeof b, "%d:%02d", m, s);
    return b;
}

// The launcher's pseudo-entry for this screen set: "apps" is not listed in the
// catalog (opening the list from itself would be odd), but old pin files may
// still point at it.
const AppEntry &apps_tile() {
    static const AppEntry e = {"apps", "Приложения", "", "grid", ""};
    return e;
}

// Tile source: built-in screens and .desktop pins both come from the shared
// catalog (screens/apps.cpp), so a pinned dillo shows up here as well.
const AppEntry *tile_entry(const std::string &id) {
    if (id == "apps") return &apps_tile();
    return app_entry(id);
}

// First word of a launch line without its path: "dillo" for "/usr/bin/dillo -x".
std::string command_base(const std::string &cmd) {
    std::string s = cmd;
    if (s.compare(0, 9, "xterm -e ") == 0) s = s.substr(9);
    size_t sp = s.find(' ');
    if (sp != std::string::npos) s = s.substr(0, sp);
    size_t slash = s.find_last_of('/');
    if (slash != std::string::npos) s = s.substr(slash + 1);
    return s;
}

// The tile geometry is shared by draw() and tap().
const int kTop = 224;          // first app row under the live tile
const int kTileW = 212;
const int kTileH = 176;
const int kGap = 8;

struct Home : ScreenView {
    struct Cell {
        int x, y, w, h;
        std::string id;
    };
    std::vector<Cell> cells;

    unsigned last_live_ = 0;
    unsigned last_meta_ = 0;
    std::string live_title_ = "Нет музыки";
    std::string live_sub_ = "MPD недоступен";
    bool live_play_ = false;

    std::string meta_files_ = "—";
    std::string meta_term_ = "—";
    std::string meta_notes_ = "—";
    std::string meta_settings_ = "—";
    std::string meta_apps_ = "—";

    const char *id() const override { return "home"; }
    bool animated() const override { return true; }

    std::string meta_for(const std::string &id) const {
        if (id == "files") return meta_files_;
        if (id == "terminal") return meta_term_;
        if (id == "notes") return meta_notes_;
        if (id == "set-root") return meta_settings_;
        if (id == "apps") return meta_apps_;
        if (const AppEntry *a = tile_entry(id)) return a->meta;
        return "";
    }

    void refresh_live() {
        MpdClient &m = mpd_client();
        if (!m.connected()) {
            live_title_ = "Нет музыки";
            live_sub_ = "MPD недоступен";
            live_play_ = false;
            return;
        }
        if (!m.has_song()) {
            live_title_ = "Нет музыки";
            live_sub_ = "очередь пуста";
            live_play_ = false;
            return;
        }

        const MpdSong &s = m.song();
        live_title_ = s.title.empty() ? base_name(s.file) : s.title;
        if (live_title_.empty()) live_title_ = "—";

        const std::string &state = m.status().state;
        const char *st = state == "play" ? "играет"
                       : state == "pause" ? "пауза"
                                          : "остановлено";
        live_play_ = state == "play";

        std::string sub;
        if (!s.artist.empty()) sub = s.artist + " · ";
        sub += st;
        double dur = m.status().duration;
        if (dur <= 0) dur = s.time;
        if (dur > 0) sub += " · " + fmt_time(dur);
        live_sub_ = sub;
    }

    void refresh_meta() {
        meta_files_ = free_text();
        meta_term_ = proc_text();
        meta_notes_ = notes_text();
        meta_settings_ = std::string(theme.name) + " · " + accent_text();
        meta_apps_ = std::to_string(app_catalog_count()) + " приложений";
    }

    void on_show() override {
        MpdClient &m = mpd_client();
        m.tick(app.now);
        last_live_ = app.now;
        refresh_live();
        refresh_meta();
        last_meta_ = app.now;
    }

    void tick(unsigned now) override {
        mpd_client().tick(now);
        if (now - last_live_ >= 1000) {
            last_live_ = now;
            refresh_live();
        }
        if (now - last_meta_ >= 10000) {
            last_meta_ = now;
            refresh_meta();
        }
    }

    // Same geometry and colors as ui_tile(), with the letter-badge fallback for
    // .desktop apps whose icon name is not in the glyph table.
    void draw_tile(Gfx &g, const AppEntry &a, int x, int y, int w, int h) {
        g.rect(x, y, w, h, theme.surf);
        app_icon(g, a, x + 16, y + 16, 34, theme.fg);
        g.text(x + 16, y + h - 52, g.fit(a.name, 16, w - 32), 16, theme.fg, TF_BOLD);
        const std::string meta = meta_for(a.id);
        if (!meta.empty())
            g.text(x + 16, y + h - 28, g.fit(meta, 12, w - 32), 12, theme.dim);
    }

    void draw(Gfx &g) override {
        ui_bg(g);
        cells.clear();

        bool live = gpins::has("player");
        int top = 40;
        if (live) {
            g.rect(24, 40, 432, 176, theme.accent);
            icon(g, "music", 40, 56, 34, theme.onacc);
            g.text(40, 168, g.fit(live_title_, 16, 356), 16,
                   theme.onacc, TF_BOLD);
            g.text(40, 194, g.fit(live_sub_, 12, 330), 12, theme.onacc);
            icon(g, live_play_ ? "pause" : "play", 412, 168, 32, theme.onacc);
            cells.push_back({24, 40, 432, 176, "player"});
            top = kTop;
        }

        // Pinned apps, two per row; a lone tile in the last row is wide. The
        // store enforces the same limit (gpins::kMaxTiles), so this break only
        // clips a legacy pins file — the editor marks those extras (P2-05).
        std::vector<const AppEntry *> apps;
        for (const std::string &pid : gpins::list()) {
            if (pid == "player") continue;
            if (const AppEntry *a = tile_entry(pid)) apps.push_back(a);
            if ((int)apps.size() >= gpins::kMaxTiles) break;
        }

        int x0 = 24, y0 = top, tw = kTileW, th = kTileH, row = 0;
        for (size_t i = 0; i < apps.size(); i += 2) {
            int y = y0 + row * (th + kGap);
            bool wide = (i + 1 == apps.size());
            int w = wide ? 432 : tw;
            draw_tile(g, *apps[i], x0, y, w, th);
            cells.push_back({x0, y, w, th, apps[i]->id});
            if (!wide) {
                draw_tile(g, *apps[i + 1], x0 + tw + kGap, y, tw, th);
                cells.push_back({x0 + tw + kGap, y, tw, th, apps[i + 1]->id});
            }
            row++;
        }

        if (apps.empty()) {
            g.rect(x0, y0, 432, th, theme.surf);
            g.text(240, y0 + 62, "+", 34, theme.accent, TF_CENTER | TF_LIGHT);
            g.text(240, y0 + 112, "Добавить плитку", 12, theme.dim, TF_CENTER);
            cells.push_back({x0, y0, 432, th, "edit"});
        } else if ((int)apps.size() < gpins::kMaxTiles && apps.size() % 2 == 0) {
            int y = y0 + row * (th + kGap);
            if (y + th <= 776) {
                g.rect(x0, y, 432, th, theme.surf);
                g.text(240, y + 62, "+", 34, theme.accent, TF_CENTER | TF_LIGHT);
                g.text(240, y + 112, "Добавить плитку", 12, theme.dim, TF_CENTER);
                cells.push_back({x0, y, 432, th, "edit"});
            }
        }

        icon(g, "chevron", 436, 768, 18, theme.dim);
    }

    // Tap on the play/pause corner: toggles without leaving the launcher.
    bool tap_toggle() {
        MpdClient &m = mpd_client();
        if (!m.connected()) {
            app.toast("MPD недоступен");
            return true;
        }
        if (!m.has_song()) {
            app.toast("Нет музыки");
            return true;
        }
        m.toggle();
        refresh_live();
        return true;
    }

    bool tap(int x, int y) override {
        for (const Cell &c : cells)
            if (hit(x, y, c.x, c.y, c.w, c.h)) {
                if (c.id == "player" && hit(x, y, 400, 156, 60, 60))
                    return tap_toggle();
                if ((c.id == "browser" && apphost_is_browser()) ||
                    (c.id == "terminal" && apphost_active() &&
                     !apphost_is_browser())) {
                    apphost_resume();
                    return true;
                }
                const AppEntry *a = tile_entry(c.id);
                if (!a) return true;
                if (!a->exec.empty()) {
                    // Same .desktop app already hosted: bring it back instead of
                    // starting a second copy in the other slot.
                    const char *run = apphost_command();
                    if (apphost_active() && run && *run &&
                        command_base(run) == command_base(a->exec)) {
                        apphost_resume();
                        return true;
                    }
                    if (!app_launch(*a))
                        app.toast("Не удалось запустить");
                    return true;
                }
                app.open(a->id.c_str());
                return true;
            }
        if (hit(x, y, 408, 744, 72, 56)) {
            app.open("apps");
            return true;
        }
        return false;
    }
};

} // namespace

ScreenView *make_home() { return new Home(); }
