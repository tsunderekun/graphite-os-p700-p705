#include "graphite.h"
#include "desktop.h"
#include "catalog.h"
#include "apphost.h"

#include <X11/keysym.h>
#include <algorithm>
#include <cstring>
#include <cstdlib>

ScreenView *make_open_with();

namespace {
struct Choice {
    std::string id, name, sub, glyph;
    bool builtin = false;
};

struct OpenWith : ScreenView {
    std::vector<Choice> choices;
    bool empty_dialog = false;
    int top = 0;
    static const int Y = 112, RH = 72, VISIBLE = 8;

    OpenWith() {
        const char *p = std::getenv("GS_OPEN_WITH_PATH");
        if (p && *p) {
            app.open_with_path = p;
            app.open_with_mime = "text/plain";
        }
        on_show();
    }
    const char *id() const override { return "open_with"; }

    void on_show() override {
        choices.clear(); top = 0;
        empty_dialog = false;
        const std::string mime = app.open_with_mime;
        desktop::Catalog &cat = desktop::catalog();
        cat.refresh();
        std::vector<const DesktopApp *> apps = cat.handlers(mime);
        const char *builtin = nullptr;
        if (mime.compare(0, 5, "text/") == 0 || mime == "application/x-fictionbook+xml" || mime == "application/epub+zip") builtin = "reader";
        else if (mime == "image/png" || mime == "image/jpeg") builtin = "viewer";
        if (builtin) choices.push_back({builtin, std::strcmp(builtin, "reader") == 0 ? "Читалка" : "Просмотрщик", "Встроенное приложение",
                                         std::strcmp(builtin, "reader") == 0 ? "note" : "grid", true});
        for (const DesktopApp *a : apps) {
            if (!a) continue;
            choices.push_back({a->id, a->name, "Внешнее приложение · " + a->exec, app_glyph(*a), false});
        }
        empty_dialog = choices.empty();
    }

    int content_height(int) const override { return Y + (int)choices.size() * RH + 100; }
    bool scrollable() const override { return choices.size() > VISIBLE; }

    void launch(const Choice &c) {
        std::string path = app.open_with_path;
        if (c.builtin) {
            app.pending_file = path;
            app.open(c.id.c_str());
        } else {
            const DesktopApp *a = desktop::catalog().find(c.id);
            if (a) {
                const AppEntry *entry = app_entry("desktop:" + a->id);
                if (!entry || !app_launch(*entry, path))
                    app.toast("Приложение запрещено политикой запуска");
            }
            app.back();
        }
    }

    void draw(Gfx &g) override {
        ui_bg(g);
        std::string subtitle = app.open_with_path.empty() ? "" : g.fit(app.open_with_path, 11, 400);
        ui_header(g, empty_dialog ? "Нет приложения" : "Открыть с помощью",
                  subtitle.c_str(), true);
        if (empty_dialog) {
            g.text(24, 138, "Для этого типа файла обработчики не найдены.", 14, theme.fg);
            row(g, 208, "Открыть как текст", "Встроенная читалка", 0);
            row(g, 280, "Открыть в браузере", "Внешний браузер", 1);
            row(g, 352, "Выбрать приложение…", "Список обработчиков", 2);
        } else {
            g.text(24, 106, "ВЫБЕРИТЕ ПРИЛОЖЕНИЕ", 11, theme.dim);
            for (int i = 0; i < VISIBLE; ++i) {
                int n = top + i;
                if (n >= (int)choices.size()) break;
                int y = Y + i * RH;
                const Choice &c = choices[(size_t)n];
                g.hline(16, y + RH - 1, 448, theme.line2);
                app_icon(g, c.glyph, c.name, 24, y + 15, 40, theme.accent);
                g.text(80, y + 17, g.fit(c.name, 16, 376), 16, theme.fg);
                g.text(80, y + 43, g.fit(c.sub, 11, 376), 11, theme.dim);
                g.rect(420, y + 14, 44, 44, theme.surf);
                g.text(442, y + 29, "ОТКРЫТЬ", 11, theme.accent, TF_CENTER);
            }
            int by = std::min(760, Y + VISIBLE * RH + 12);
            g.rect(24, by, 432, 48, theme.surf); g.frame(24, by, 432, 48, theme.line2);
            g.text(240, by + 17, "Отмена", 14, theme.fg, TF_CENTER);
        }
    }

    void row(Gfx &g, int y, const char *name, const char *sub, int n) {
        g.rect(20, y, 440, 60, theme.surf); g.frame(20, y, 440, 60, theme.line2);
        g.text(36, y + 10, name, 14, theme.fg);
        g.text(36, y + 34, sub, 11, theme.dim);
        (void)n;
    }

    bool tap(int x, int y) override {
        if (y >= 32 && y < 96 && x < 52) { app.back(); return true; }
        if (empty_dialog) {
            if (y >= 208 && y < 268) { app.pending_file = app.open_with_path; app.open("reader"); return true; }
            if (y >= 280 && y < 340) {
                DesktopApp browser;
                browser.exec = "dillo"; browser.exec_raw = "dillo";
                std::vector<std::string> args;
                if (desktop::tokenize_exec(browser.exec_raw, false, args,
                                           app.open_with_path)) {
                    std::vector<const char *> argv;
                    for (const std::string &arg : args) argv.push_back(arg.c_str());
                    argv.push_back(nullptr);
                    if (!apphost_launch_argv(argv.data())) app.toast("Не удалось запустить");
                } else {
                    app.toast("Некорректный путь к файлу");
                }
                app.back(); return true;
            }
            if (y >= 352 && y < 412) {
                desktop::Catalog &cat = desktop::catalog();
                for (const DesktopApp &a : cat.apps())
                    choices.push_back({a.id, a.name, "Приложение · " + a.exec, app_glyph(a), false});
                empty_dialog = choices.empty();
                return true;
            }
            app.back(); return true;
        }
        if (y >= Y && y < Y + VISIBLE * RH) {
            int i = top + (y - Y) / RH;
            if (i >= 0 && i < (int)choices.size()) launch(choices[(size_t)i]);
            return true;
        }
        if (y >= 720) { app.back(); return true; }
        return true;
    }
    bool key(int k, bool down) override {
        if (!down) return false;
        if (k == XK_Escape || k == XK_BackSpace) { app.back(); return true; }
        return false;
    }
};
}

ScreenView *make_open_with() { return new OpenWith(); }
