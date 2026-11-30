#include "graphite.h"
#include "mpd.h"
#include "input.h"
#include "format.h"

#include <algorithm>

namespace {
struct Playlists : ScreenView {
    TextField name_{64};
    KbModel keyboard_;
    int scroll_ = 0, pending_delete_ = -1;
    bool keyboard_open_ = false;
    bool overwrite_ok_ = false;
    const char *id() const override { return "playlists"; }
    // MPD replies only advance in tick(); without it save/load never run.
    bool animated() const override { return true; }
    void on_show() override { mpd_client().playlists_refresh(); }
    void tick(unsigned now) override {
        MpdClient &m = mpd_client();
        m.tick(now);
        if (m.connected() && m.playlists_dirty() && !m.playlists_loading()) m.list_playlists();
    }
    void draw(Gfx &g) override {
        ui_bg(g);
        MpdClient &m = mpd_client();
        ui_header(g, "Плейлисты", m.playlists_loading() ? "ЗАГРУЗКА…" : "MPD", true);
        if (keyboard_open_) {
            g.rect(24, 104, 432, 44, theme.surf);
            g.frame(24, 104, 432, 44, overwrite_ok_ ? theme.accent : theme.line2);
            std::string typed = name_.text().empty() ? "Имя плейлиста" : name_.text();
            g.text(36, 114, g.fit(typed, 15, overwrite_ok_ ? 292 : 336), 15,
                   name_.text().empty() ? theme.dim : theme.fg);
            g.text(448, 120, overwrite_ok_ ? "ПЕРЕЗАПИСАТЬ?" : "OK", 11,
                   name_.text().empty() ? theme.dim : theme.accent, TF_RIGHT);
            if (overwrite_ok_)
                g.text(24, 160, "Плейлист уже есть — ОК перезапишет", 11, theme.accent);
        } else {
            g.text(24, 112, "СОХРАНИТЬ ОЧЕРЕДЬ…", 12, m.connected() ? theme.accent : theme.dim);
            g.hline(24, 139, 432, theme.line2);
        }
        const auto &v = m.stored_playlists();
        int top = keyboard_open_ ? (overwrite_ok_ ? 184 : 148) : 148;
        int bottom = keyboard_open_ ? 512 : 800;
        if (v.empty() && !m.playlists_loading()) {
            g.text(240, 320, "Плейлистов нет", 18, theme.dim, TF_CENTER);
            g.text(240, 352, "Сохраните текущую очередь", 12, theme.dim, TF_CENTER);
        }
        for (int i = scroll_; i < (int)v.size(); ++i) {
            int y = top + (i-scroll_)*64;
            if (y >= bottom) break;
            g.text(24, y+12, g.fit(v[i].name, 16, 330), 16, theme.fg);
            g.text(24, y+38, v[i].tracks >= 0 ? ru_count(v[i].tracks, "трек", "трека", "треков") : "MPD-плейлист", 12, theme.dim);
            if (pending_delete_ == i) g.text(456, y+24, "УДАЛИТЬ?", 11, theme.accent, TF_RIGHT);
            else g.text(456, y+24, "УДАЛИТЬ", 11, theme.dim, TF_RIGHT);
            g.hline(24, y+63, 432, theme.line2);
        }
        const int view_h = bottom - top;
        const int content = (int)v.size()*64;
        if (content > view_h) {
            const int maxs = content - view_h;
            const int thumb = std::max(24, view_h * view_h / content);
            const int sy = top + (view_h - thumb) * std::min(scroll_*64, maxs) / maxs;
            g.rect(476, top, 2, view_h, theme.track);
            g.rect(476, sy, 2, thumb, theme.dim);
        }
        if (keyboard_open_) keyboard_.draw(g);
        if (!m.playlist_error().empty()) g.text(240, 470, g.fit(m.playlist_error(), 11, 440), 11, theme.accent, TF_CENTER);
    }
    void save_playlist() {
        MpdClient &m = mpd_client();
        if (name_.text().empty()) { app.toast("Введите имя"); return; }
        if (!mpd_valid_playlist_name(name_.text())) { app.toast("Недопустимое имя"); return; }
        if (!m.connected()) { app.toast("MPD недоступен"); return; }
        for (const auto &p : m.stored_playlists())
            if (p.name == name_.text() && !overwrite_ok_) {
                overwrite_ok_ = true;     // the field asks for a second OK
                return;
            }
        m.save(name_.text());
        m.playlists_refresh();
        keyboard_open_ = false;
        pending_delete_ = -1;
        overwrite_ok_ = false;
        name_.clear();
        app.toast("Сохраняю плейлист");
    }
    bool tap(int x, int y) override {
        MpdClient &m = mpd_client();
        if (keyboard_open_) {
            if (y >= 104 && y < 148) {
                if (x >= 380) save_playlist();
                return true;
            }
            if (y >= 512) {
                InputEvent e = keyboard_.hit(x,y);
                if (e.action == InputAction::Character) { name_.insert(e.codepoint); overwrite_ok_ = false; }
                else if (e.action == InputAction::Space) { name_.insert(' '); overwrite_ok_ = false; }
                else if (e.action == InputAction::Backspace) { name_.backspace(); overwrite_ok_ = false; }
                else if (e.action == InputAction::Enter) save_playlist();
                else if (e.action == InputAction::Cancel) keyboard_open_ = false;
            }
            return true;
        }
        if (y < 96 && x < 80) { app.back(); return true; }
        if (y >= 96 && y < 148) { name_.clear(); overwrite_ok_ = false; keyboard_open_ = true; pending_delete_ = -1; return true; }
        if (y >= 148 && !m.stored_playlists().empty()) {
            int i = (y-148)/64 + scroll_;
            if (i >= 0 && i < (int)m.stored_playlists().size()) {
                const auto &p = m.stored_playlists()[i];
                if (x >= 350) {
                    if (pending_delete_ == i) { m.remove_playlist(p.name); pending_delete_=-1; app.toast("Удаляю плейлист"); }
                    else pending_delete_=i;
                } else if (m.connected()) { m.load(p.name); m.play(); app.replace("player"); }
                else app.toast("MPD недоступен");
                return true;
            }
        }
        return false;
    }
    bool drag(int, int y, int, int dy) override {
        if (y < 148 || keyboard_open_) return false;
        int max = std::max(0, (int)mpd_client().stored_playlists().size()*64 - (800-148));
        int before=scroll_; scroll_ = std::max(0, std::min(max, scroll_ - dy/64)); return before != scroll_;
    }
};
}
ScreenView *make_playlists() { return new Playlists(); }
