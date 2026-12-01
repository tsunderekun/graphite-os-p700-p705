// apps — the launcher list. The catalog is built-in shell screens plus every
// visible .desktop application (parsed in src/desktop.cpp). Pins keep ids:
// built-in screens as-is ("player"), foreign apps as "desktop:<file>.desktop".
// Geometry stays as before: 56 px rows under a 96 px header, pin control on the
// right (48 px column, the whole row is >= 44 px tall).
#include "graphite.h"
#include "pins.h"
#include "input.h"
#include "desktop.h"
#include "catalog.h"
#include "apphost.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

// ---------------------------------------------------------------- pins store
// One id per line in /home/user/.config/graphite/pins. Shared by the "apps"
// and "edit" screens: state is loaded once and kept in memory.
//
// The limit is the visible one: home draws the live player plus kMaxTiles app
// tiles (the store used to allow 16 while home stopped at six, so a
// seventh pin was stored but never drawn — P2-05). The only place that adds a
// pin therefore enforces kMaxTiles and reports "full" to the caller. A legacy
// file with more ids is read in full: those pins stay in the list, the editor
// marks them as not fitting and can remove them, so nothing is lost silently.
namespace gpins {

namespace {

const char *kPath = "/home/user/.config/graphite/pins";
const size_t kMaxStored = 64;   // file ceiling only; the visible limit is kMaxTiles
const char *kDefaults[] = {"player", "files", "terminal", "set-root", "notes", "reader"};

std::vector<std::string> g_ids;
bool g_loaded = false;

// A pin that home can actually draw: a catalog screen or .desktop app, plus
// the launcher's own "apps" pseudo-tile (home.cpp, apps_tile()). The live
// player tile is drawn separately and does not consume an app slot.
bool is_tile(const std::string &id) {
    if (id == "player") return false;
    if (id == "apps") return true;
    return app_entry(id) != nullptr;
}

void ensure_dir() {
    ::mkdir("/home/user", 0755);
    ::mkdir("/home/user/.config", 0755);
    ::mkdir("/home/user/.config/graphite", 0755);
}

void save() {
    ensure_dir();
    std::string tmp = std::string(kPath) + ".tmp";
    FILE *f = std::fopen(tmp.c_str(), "wb");
    if (!f) return;
    for (const std::string &id : g_ids) std::fprintf(f, "%s\n", id.c_str());
    std::fflush(f);
    ::fsync(fileno(f));
    std::fclose(f);
    std::rename(tmp.c_str(), kPath);
}

void load() {
    if (g_loaded) return;
    g_loaded = true;
    ensure_dir();

    FILE *f = std::fopen(kPath, "rb");
    if (!f) {
        for (const char *id : kDefaults) g_ids.push_back(id);
        save();
        return;
    }
    char line[256];
    while (std::fgets(line, sizeof line, f) && g_ids.size() < kMaxStored) {
        std::string s(line);
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r' ||
                              s.back() == ' ' || s.back() == '\t'))
            s.pop_back();
        size_t p = 0;
        while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) p++;
        s = s.substr(p);
        if (s.empty() || s[0] == '#') continue;
        // The same id twice is one pin; a repeated line must not eat a slot.
        bool dup = false;
        for (const std::string &e : g_ids)
            if (e == s) { dup = true; break; }
        if (!dup) g_ids.push_back(s);
    }
    std::fclose(f);
}

} // namespace

int tile_count() {
    load();
    int n = 0;
    for (const std::string &id : g_ids)
        if (is_tile(id)) n++;
    return n;
}

int overflow() {
    int n = tile_count() - kMaxTiles;
    return n > 0 ? n : 0;
}

bool full() { return tile_count() >= kMaxTiles; }

const std::vector<std::string> &list() {
    load();
    return g_ids;
}

bool has(const std::string &id) {
    load();
    for (const std::string &s : g_ids)
        if (s == id) return true;
    return false;
}

// Toggle::Full when the home screen already holds kMaxTiles app tiles: the
// caller shows a toast instead of storing a pin that would stay invisible.
Toggle toggle(const std::string &id) {
    load();
    for (size_t i = 0; i < g_ids.size(); i++) {
        if (g_ids[i] == id) {
            g_ids.erase(g_ids.begin() + (long)i);
            save();
            return Toggle::Removed;
        }
    }
    if (is_tile(id) && tile_count() >= kMaxTiles) return Toggle::Full;
    g_ids.push_back(id);
    save();
    return Toggle::Added;
}

void remove(const std::string &id) {
    load();
    for (size_t i = 0; i < g_ids.size(); i++) {
        if (g_ids[i] == id) {
            g_ids.erase(g_ids.begin() + (long)i);
            save();
            return;
        }
    }
}

} // namespace gpins

// ---------------------------------------------------------------- catalog
namespace {

const AppEntry kBuiltin[] = {
    {"player",   "Музыка",    "плеер",          "music",    ""},
    {"files",    "Файлы",     "/media/sd",      "folder",   ""},
    {"terminal", "Терминал",  "shell",          "terminal", ""},
    {"browser",  "Браузер",   "dillo · офлайн", "globe",    ""},
    {"set-root", "Настройки", "тема и звук",    "sliders",  ""},
    {"notes",    "Заметки",   "заметки",        "note",     ""},
    {"reader",   "Читалка",   "TXT-книги",      "note",     ""},
    {"viewer",   "Фотографии", "PNG · JPEG",    "grid",     ""},
    {"clock",    "Часы",      "время · таймер", "clock",    ""},
    {"usb",      "USB",       "статус · без переключения", "terminal", ""},
};

std::string lower_ascii(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}

// UTF-8 aware lowercasing for the search field: ASCII A-Z, Cyrillic А-Я and
// Ё. Every codepoint is decoded and re-encoded, so the comparison never
// depends on which side (query or catalog text) carries which case. Byte-wise
// tolower() cannot do this: it leaves every Cyrillic letter alone, which is
// why "т" used to miss "Терминал".
std::string lower_utf8(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) {
            out += (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : (char)c;
            ++i;
            continue;
        }
        size_t len = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3
                   : (c & 0xF8) == 0xF0 ? 4 : 0;
        if (len == 0 || i + len > s.size()) {   // malformed: keep the byte
            out += (char)c;
            ++i;
            continue;
        }
        unsigned cp = c & (0xFF >> (len + 1));
        for (size_t k = 1; k < len; ++k)
            cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
        if (cp >= 0x410 && cp <= 0x42F) cp += 0x20;        // А-Я -> а-я
        else if (cp == 0x401) cp = 0x451;                  // Ё -> ё
        else if (cp >= 0x400 && cp <= 0x40F) cp += 0x50;   // І-Џ -> і-џ
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) {
            out += (char)(0xC0 | (cp >> 6));
            out += (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += (char)(0xE0 | (cp >> 12));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        } else {
            out += (char)(0xF0 | (cp >> 18));
            out += (char)(0x80 | ((cp >> 12) & 0x3F));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        }
        i += len;
    }
    return out;
}

std::string file_stem(const std::string &file) {
    std::string s = file;
    size_t slash = s.find_last_of('/');
    if (slash != std::string::npos) s = s.substr(slash + 1);
    if (s.size() > 8 && s.compare(s.size() - 8, 8, ".desktop") == 0)
        s = s.substr(0, s.size() - 8);
    return s;
}

// First word of a launch line, path stripped: "dillo" for "/usr/bin/dillo %u".
std::string exec_base(const std::string &cmd) {
    std::string s = cmd;
    if (s.compare(0, 9, "xterm -e ") == 0) s = s.substr(9);   // Terminal=true
    size_t sp = s.find(' ');
    if (sp != std::string::npos) s = s.substr(0, sp);
    size_t slash = s.find_last_of('/');
    if (slash != std::string::npos) s = s.substr(slash + 1);
    return s;
}

// Known .desktop names -> glyphs that already exist in the shell. Matched as a
// whole word against Icon=, the file stem and the Exec basename, so "st" does
// not fire on unrelated names. Everything else gets a letter badge.
struct GlyphRule {
    const char *key;
    const char *glyph;
};

const GlyphRule kGlyphs[] = {
    {"dillo",      "globe"},
    {"netsurf",    "globe"},
    {"pcmanfm",    "folder"},
    {"thunar",     "folder"},
    {"nautilus",   "folder"},
    {"mupdf",      "note"},
    {"xpdf",       "note"},
    {"evince",     "note"},
    {"mousepad",   "note"},
    {"leafpad",    "note"},
    {"gedit",      "note"},
    {"geany",      "note"},
    {"gpicview",   "grid"},
    {"eog",        "grid"},
    {"feh",        "grid"},
    {"xterm",      "terminal"},
    {"uxterm",     "terminal"},
    {"st",         "terminal"},
    {"urxvt",      "terminal"},
    {"htop",       "terminal"},
    {"vim",        "note"},
    {"nvim",       "note"},
    {"yad",        "info"},
    {"zenity",     "info"},
    {"xmessage",   "info"},
    {"info",       "info"},
    {"xarchiver",  "storage"},
    {"file-roller","storage"},
    {"engrampa",   "storage"},
    {"galculator", "grid"},
    {"tint2",      "sliders"},
    {"openbox",    "grid"},
};

std::string glyph_for(const DesktopApp &d) {
    const std::string keys[3] = {lower_ascii(d.icon), lower_ascii(file_stem(d.id)),
                                 lower_ascii(exec_base(d.exec))};
    for (const GlyphRule &r : kGlyphs)
        for (const std::string &k : keys)
            if (k == r.key) return r.glyph;
    return "";
}

// First UTF-8 codepoint of name, ASCII-uppercased for the badge.
std::string first_letter(const std::string &name) {
    size_t i = 0;
    while (i < name.size() && (name[i] == ' ' || name[i] == '\t')) i++;
    if (i >= name.size()) return "?";
    unsigned char c = (unsigned char)name[i];
    size_t len = (c & 0x80) == 0 ? 1 : (c & 0xE0) == 0xC0 ? 2
                : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
    std::string out = name.substr(i, len);
    if (out.size() == 1 && out[0] >= 'a' && out[0] <= 'z') out[0] = (char)(out[0] - 'a' + 'A');
    return out;
}

std::vector<AppEntry> g_catalog;
unsigned g_catalog_gen = 0;   // catalog generation the cache was built from

void rebuild(const std::vector<DesktopApp> &apps) {
    g_catalog.clear();
    for (const AppEntry &e : kBuiltin) g_catalog.push_back(e);
    for (const DesktopApp &d : apps) {
        AppEntry e;
        e.id = "desktop:" + d.id;
        e.name = d.name;
        const std::string base = exec_base(d.exec);
        e.meta = base.empty() ? ".desktop" : base + " · .desktop";
        e.glyph = glyph_for(d);
        e.exec = d.exec;
        e.desktop_id = d.id;
        g_catalog.push_back(std::move(e));
    }
}

} // namespace

const std::vector<AppEntry> &app_catalog() {
    desktop::Catalog &c = desktop::catalog();
    // Cheap stat signature, and at most once a second: screens call this from
    // draw()/tap() and the app catalog is not expected to change faster.
    static unsigned last_check = 0;
    if (last_check == 0 || app.now - last_check >= 1000) {
        last_check = app.now ? app.now : 1;
        c.refresh();
    }
    if (g_catalog_gen != c.generation()) {
        rebuild(c.apps());
        g_catalog_gen = c.generation();
    }
    return g_catalog;
}

const AppEntry *app_entry(const std::string &id) {
    for (const AppEntry &e : app_catalog())
        if (e.id == id) return &e;
    return nullptr;
}

bool app_launch(const AppEntry &entry, const std::string &path) {
    if (entry.desktop_id.empty()) return false;
    const DesktopApp *d = desktop::catalog().find(entry.desktop_id);
    if (!d || !desktop::launch_allowed(*d)) return false;
    std::vector<std::string> args;
    if (!desktop::command_argv(*d, path, args) || args.empty()) return false;
    std::string resolved;
    if (!desktop::resolve_executable(args[0], resolved)) return false;
    args[0] = resolved;
    if (args[0] == "/usr/bin/xterm" || args[0] == "/usr/local/bin/xterm" || args[0] == "/bin/xterm") {
        if (args.size() < 3 || !desktop::resolve_executable(args[2], resolved)) return false;
        args[2] = resolved;
    }
    std::vector<const char *> argv;
    argv.reserve(args.size() + 1);
    for (const std::string &arg : args) argv.push_back(arg.c_str());
    argv.push_back(nullptr);
    return apphost_launch_argv(argv.data());
}

int app_catalog_count() { return (int)app_catalog().size(); }

std::string app_glyph(const DesktopApp &app) { return glyph_for(app); }

void app_icon(Gfx &g, const std::string &glyph, const std::string &name,
              int x, int y, int size, uint16_t color) {
    if (!glyph.empty()) {
        icon(g, glyph.c_str(), x, y, size, color);
        return;
    }
    g.frame(x + 1, y + 1, size - 2, size - 2, color);
    const int px = size >= 30 ? 15 : 12;
    g.text(x + size / 2, y + (size - px) / 2, first_letter(name), px, color,
           TF_CENTER | TF_BOLD);
}

void app_icon(Gfx &g, const AppEntry &entry, int x, int y, int size,
              uint16_t color) {
    app_icon(g, entry.glyph, entry.name, x, y, size, color);
}

// ---------------------------------------------------------------- apps
namespace {

const int kTop = 96;
const int kRow = 56;
const int kPinX = 408;   // pin control starts here, 48 px wide
const int kListRows = 12;   // visible rows with the keyboard closed
const int kSearchRows = 7;  // visible rows above the on-screen keyboard

struct Apps : ScreenView {
    TextField query{120};
    KbModel keyboard;
    bool searching = false;
    bool keyboard_open = false;
    int scroll = 0, drag_px = 0;
    Apps() { gpins::list(); }

    const char *id() const override { return "apps"; }

    int rows_visible() const { return (searching && keyboard_open) ? kSearchRows : kListRows; }

    // Indices into app_catalog() that pass the search filter. Both sides go
    // through lower_utf8(), so case never changes the result set: "т" and "Т"
    // return the same rows, Cyrillic included.
    std::vector<int> matching(const std::vector<AppEntry> &all) const {
        std::vector<int> out;
        const std::string q = lower_utf8(query.text());
        for (size_t i = 0; i < all.size(); i++) {
            if (!searching || q.empty()) {
                out.push_back((int)i);
                continue;
            }
            if (lower_utf8(all[i].name + " " + all[i].meta).find(q) != std::string::npos)
                out.push_back((int)i);
        }
        return out;
    }

    int max_scroll(size_t matches) const {
        int max = (int)matches * kRow - rows_visible() * kRow;
        return max > 0 ? max : 0;
    }

    void draw(Gfx &g) override {
        ui_bg(g);
        const std::vector<AppEntry> &all = app_catalog();
        const std::vector<int> rows = matching(all);
        // Pin budget is visible in the header: the same number home can draw.
        const int pinned = gpins::tile_count();
        std::string sub = (searching ? "ПОИСК · " : "ВСЕ · ") +
                          std::to_string(rows.size()) + " · ПЛИТКИ " +
                          std::to_string(pinned) + "/" +
                          std::to_string(gpins::kMaxTiles);
        int y = ui_header(g, "Приложения", sub.c_str(), false);
        if (searching) {
            g.rect(24, 64, 432, 40, theme.surf2); g.frame(24, 64, 432, 40, theme.line2);
            g.text(36, 76, query.text().empty() ? "Поиск приложений…" : query.text(), 14,
                   query.text().empty() ? theme.dim : theme.fg);
            g.text(438, 76, "×", 18, theme.dim, TF_CENTER);
            y = 112;
        }
        const int bottom = (searching && keyboard_open) ? 512 : 800;
        if (scroll > max_scroll(rows.size())) scroll = max_scroll(rows.size());
        if (scroll < 0) scroll = 0;

        for (size_t n = 0; n < rows.size(); n++) {
            const AppEntry &e = all[(size_t)rows[n]];
            int ry = y + (int)n * kRow - scroll;
            // Clip to the list body: a scrolled row must not paint over the
            // header or the search field above it.
            if (ry < y || ry >= bottom) continue;
            g.hline(0, ry, 480, theme.line2);
            app_icon(g, e, 24, ry + 16, 24, theme.fg);
            g.text(60, ry + 7, g.fit(e.name, 16, 340), 16, theme.fg);
            g.text(60, ry + 29, g.fit(e.meta, 12, 340), 12, theme.dim);

            if (gpins::has(e.id)) {
                icon(g, "check", 432, ry + 17, 22, theme.accent);
            } else {
                icon(g, "plus", 433, ry + 18, 20, theme.dim);
            }
        }
        if (searching && keyboard_open) {
            keyboard.draw(g);
        } else if (gpins::full()) {
            // A persistent state, not just the toast: the footer says why a
            // plus cannot add anything right now.
            std::string hint = "Пуск полон · " + std::to_string(pinned) + "/" +
                               std::to_string(gpins::kMaxTiles) +
                               " — уберите плитку, чтобы добавить";
            g.text(24, y + (int)rows.size() * kRow + 16, hint, 12, theme.dim);
        } else if (y + (int)rows.size() * kRow + 16 <= 780) {
            g.text(24, y + (int)rows.size() * kRow + 16,
                   "+ закрепить · ✓ убрать · долгое — правка", 12, theme.dim);
        }
    }

    bool tap(int x, int y) override {
        if (searching && y >= 64 && y < 108) { if (x >= 400) { query.clear(); scroll=0; } else keyboard_open=true; return true; }
        if (y >= 32 && y < 96 && x >= 64 && x < 300) { searching = !searching; query.clear(); scroll = 0; return true; }
        if (searching && keyboard_open && y >= 512) {
            InputEvent e = keyboard.hit(x,y);
            if (e.action == InputAction::Character) query.insert(e.codepoint);
            else if (e.action == InputAction::Space) query.insert(' ');
            else if (e.action == InputAction::Backspace) query.backspace();
            else if (e.action == InputAction::Cancel) keyboard_open = false;
            scroll = 0; return true;
        }
        const std::vector<AppEntry> &all = app_catalog();
        const std::vector<int> rows = matching(all);
        int start = searching ? 112 : kTop;
        if (y < start || y >= (searching && keyboard_open ? 512 : 800)) return false;
        int target = (y - start + scroll) / kRow;
        if (target < 0 || (size_t)target >= rows.size()) return true;
        const AppEntry &e = all[(size_t)rows[(size_t)target]];
        if (x >= kPinX) {
            if (gpins::toggle(e.id) == gpins::Toggle::Full) {
                std::string msg = "Пуск полон: " + std::to_string(gpins::kMaxTiles) +
                                  " плиток — уберите одну";
                app.toast(msg.c_str());
            }
            return true;
        }
        if (e.exec.empty()) {
            app.open(e.id.c_str());
        } else if (!app_launch(e)) {
            app.toast("Не удалось запустить");
        }
        return true;
    }

    bool drag(int, int, int, int dy) override {
        const std::vector<int> rows = matching(app_catalog());
        int max = max_scroll(rows.size());
        drag_px += dy; int nrows=drag_px/kRow; if(!nrows) return false;
        drag_px -= nrows*kRow; int next=scroll-nrows*kRow;
        if (next < 0) next = 0;
        if (next > max) next = max;
        bool changed=next!=scroll; scroll=next; return changed;
    }

    bool key(int k, bool down) override {
        if (!searching || !down) return false;
        if (k == 0xff1b || k == 0xff08) { if(keyboard_open) keyboard_open=false; else searching=false; return true; }
        return false;
    }

    bool longtap(int x, int y) override {
        int start = searching ? 112 : kTop;
        if (y < start || y >= (searching && keyboard_open ? 512 : 800)) return false;
        if (x >= kPinX) return false;
        app.open("edit");
        return true;
    }
};

} // namespace

ScreenView *make_apps() { return new Apps(); }
