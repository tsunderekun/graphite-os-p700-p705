// Библиотека — альбомы из индекса MpdClient (один listallinfo -> library.tsv).
//
// Тап по строке: clear + все треки альбома + play, затем возврат в «Сейчас».
// «ИГРАТЬ ВСЁ» в шапке: clear + вся библиотека + play. «ОБНОВИТЬ»: перечитать
// listallinfo (обычно индекс обновляется сам по db_update / idle database).
#include "graphite.h"
#include "mpd.h"
#include "input.h"
#include "format.h"

#include <X11/XF86keysym.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

const int HEAD_H = 96;          // ui_header height (32 + 64)
const int TOOL_Y = 96;
const int TOOL_H = 44;
const int LIST_TOP = 140;
const int ROW_H = 80;
const int LIST_VIEW = 800 - LIST_TOP;

std::string fmt_time(int sec) {
    if (sec < 0) sec = 0;
    int h = sec / 3600;
    int m = (sec / 60) % 60;
    int s = sec % 60;
    char buf[32];
    if (h > 0)
        std::snprintf(buf, sizeof(buf), "%d:%02d:%02d", h, m, s);
    else
        std::snprintf(buf, sizeof(buf), "%d:%02d", m, s);
    return buf;
}

struct Library : ScreenView {
    int scroll_ = 0;
    int swipe_ = 0;
    unsigned now_ = 0;
    TextField filter_{120};
    KbModel keyboard_;
    bool keyboard_open_ = false;
    int saved_scroll_ = 0;
    std::string pending_query_;
    unsigned query_changed_ = 0;
    std::string submitted_query_;
    std::string last_error_;
    int action_track_ = -1;

    const char *id() const override { return "library"; }
    bool animated() const override { return true; }

    void on_show() override {
        scroll_ = saved_scroll_;
        mpd_client().library_check();   // one stats call per visit, not per tick
        const char *demo_search = std::getenv("GS_DEMO_SEARCH");
        if (demo_search && *demo_search) filter_.set_text(demo_search);
    }

    void tick(unsigned now) override {
        now_ = now;
        MpdClient &m = mpd_client();
        m.set_library_watch(true);
        m.tick(now);

        // Surface a refresh/connection failure once; the empty state already
        // prints it, but with cached albums the list would otherwise hide it.
        const std::string &err = m.library_error();
        if (err.empty()) {
            last_error_.clear();
        } else if (err != last_error_) {
            last_error_ = err;
            if (!m.albums().empty()) app.toast(err.c_str(), 2500);
        }

        const std::string q = filter_.text();
        if (q.size() >= 2 && q != submitted_query_ && q != pending_query_) {
            pending_query_ = q;
            query_changed_ = now;
        }
        if (q.size() < 2) {
            pending_query_.clear(); submitted_query_.clear();
            m.clear_search();
        } else if (!pending_query_.empty() && (unsigned)(now - query_changed_) >= 300) {
            submitted_query_ = pending_query_;
            pending_query_.clear();
            m.search_tracks(submitted_query_);
        }

        // Thumbnails for the visible rows only, top of the list first.
        const std::vector<LibraryAlbum> &al = m.albums();
        int first = 0;
        int last = std::max(0, (800 - (keyboard_open_ ? 216 : 188)) / ROW_H + 2);
        for (int i = 0; i < (int)al.size(); i++) {
            if (!matches(al[i])) continue;
            if (first++ < scroll_ / ROW_H) continue;
            if (first > scroll_ / ROW_H + last) break;
            m.want_cover(cover_key(al[i].artist, al[i].album, al[i].uri),
                         al[i].uri, false);
        }


        int filtered = 0;
        for (const LibraryAlbum &a : m.albums()) if (matches(a)) filtered++;
        const int search_extra = active_search(m) ? 40 + (int)m.search_results().size() * 64 : 0;
        const int maxs = std::max(0, filtered * ROW_H + search_extra - (800 - (keyboard_open_ ? 216 : 188)));
        if (scroll_ > maxs) scroll_ = maxs;
        if (scroll_ < 0) scroll_ = 0;
    }

    std::string subtitle(const MpdClient &m) const {
        const int n = (int)m.albums().size();
        if (!m.connected()) return "MPD недоступен";
        if (m.library_state() == LIB_LOADING && n == 0)
            return "Обновление библиотеки…";
        if (n == 0) return "Нет музыки";
        return ru_count(n, "альбом", "альбома", "альбомов") + " · " +
               ru_count(m.library_songs(), "трек", "трека", "треков");
    }

    bool matches(const LibraryAlbum &a) const {
        std::string q = filter_.text(), hay = a.album + " " + a.artist;
        auto lower = [](std::string &s) {
            for (char &c : s) if (c >= 'A' && c <= 'Z') c += 32;
        };
        lower(q); lower(hay);
        return q.empty() || hay.find(q) != std::string::npos;
    }

    bool active_search(const MpdClient &m) const {
        return filter_.text().size() >= 2 && submitted_query_ == filter_.text() &&
               m.search_query() == submitted_query_;
    }

    void draw(Gfx &g) override {
        ui_bg(g);

        MpdClient &m = mpd_client();
        const std::vector<LibraryAlbum> &al = m.albums();
        const int n = (int)al.size();
        const bool live = m.connected();
        const int state = m.library_state();

        // List first; the header is repainted over its top edge (no clipping).
        const int list_top = 188;
        const int view_top = keyboard_open_ ? 216 : list_top;
        const int view_h = 800 - view_top;
        int filtered = 0;
        for (const LibraryAlbum &a : al) if (matches(a)) filtered++;
        const bool searching = active_search(m);
        int content = filtered * ROW_H + (searching ? 40 + (int)m.search_results().size() * 64 : 0);
        if (filtered > 0 || searching) {
            int y = view_top - scroll_;
            if (searching) {
                const int count = (int)m.search_results().size();
                if (y + 40 > view_top) {
                    g.text(24, y + 14, m.search_loading() ? "ПОИСК…" : "ТРЕКИ", 11, theme.dim);
                    if (!m.search_loading() && count > 0)
                        g.text(456, y + 14, std::to_string(count), 11, theme.dim, TF_RIGHT);
                }
                y += 40;
                const auto &songs = m.search_results();
                for (size_t i = 0; i < songs.size(); ++i, y += 64) {
                    if (y >= 800) break;
                    if (y + 64 <= view_top) continue;
                    const MpdSong &s = songs[i];
                    const std::string title = s.title.empty() ? s.file : s.title;
                    g.text(24, y + 10, g.fit(title, 15, 370), 15, theme.fg);
                    std::string meta = s.artist;
                    if (!s.album.empty()) meta += (meta.empty() ? "" : " · ") + s.album;
                    g.text(24, y + 34, g.fit(meta, 12, 370), 12, theme.dim);
                    if (s.time > 0) g.text(456, y + 34, fmt_time(s.time), 12, theme.dim, TF_RIGHT);
                    g.hline(0, y + 63, 480, theme.line2);
                }
            }
            for (int i = 0; i < n; i++) {
                if (!matches(al[i])) continue;
                if (y >= 800) break;
                if (y + ROW_H <= view_top) { y += ROW_H; continue; }
                draw_row(g, y, al[i], i);
                y += ROW_H;
            }

            const int maxs = std::max(0, content - view_h);
            if (maxs > 0) {
                int thumb = std::max(24, view_h * view_h / content);
                int sy = view_top + (view_h - thumb) * scroll_ / maxs;
                g.rect(476, view_top, 2, view_h, theme.track);
                g.rect(476, sy, 2, thumb, theme.dim);
            }
        }

        // Header + toolbar over the list.
        g.rect(0, 32, 480, list_top - 32, theme.bg);
        g.hline(0, HEAD_H - 1, 480, theme.line2);

        std::string sub = subtitle(m);
        ui_header(g, "Библиотека", sub.c_str(), true);

        const bool can_play = live && n > 0;
        g.text(24, TOOL_Y + 14, "ИГРАТЬ ВСЁ", 11,
               can_play ? theme.accent : theme.dim);
        g.text(456, TOOL_Y + 14, "ОБНОВИТЬ", 11,
               live ? theme.dim : theme.track, TF_RIGHT);
        g.text(250, TOOL_Y + 14, "ПЛЕЙЛИСТЫ", 11, theme.accent, TF_CENTER);
        g.rect(24, 140, 432, 48, theme.surf);
        g.frame(24, 140, 432, 48, theme.line2);
        std::string query = filter_.text().empty() ? "Альбом или исполнитель" : filter_.text();
        g.text(36, 156, g.fit(query, 14, 354), 14, filter_.text().empty() ? theme.dim : theme.fg);
        if (filter_.text().empty())
            icon(g, "keyboard", 420, 152, 24, theme.dim);
        else
            icon(g, "close", 420, 152, 24, theme.dim);
        g.hline(0, list_top - 1, 480, theme.line2);
        if (keyboard_open_) keyboard_.draw(g);
        const bool pending = filter_.text().size() >= 2 && submitted_query_ != filter_.text();
        if (pending && filtered == 0)
            g.text(240, view_top + 160, "Поиск…", 15, theme.dim, TF_CENTER);
        else if (!filter_.text().empty() && filtered == 0 &&
                 (!searching || (m.search_results().empty() && !m.search_loading())))
            g.text(240, view_top + 160, "Ничего не найдено", 15, theme.dim, TF_CENTER);
        if (searching && !m.search_error().empty())
            g.text(240, view_top + 160, g.fit(m.search_error(), 12, 440), 12, theme.dim, TF_CENTER);
        if (action_track_ >= 0) {
            int top = 800 - 3 * 48;
            g.rect(0, top, 480, 3 * 48, theme.bg);
            g.hline(0, top, 480, theme.line2);
            const char *labels[] = {"Играть", "Следующим", "В очередь"};
            for (int i = 0; i < 3; ++i) {
                int yy = top + i * 48;
                if (i) g.hline(24, yy, 432, theme.line2);
                g.text(24, yy + 16, labels[i], 14, theme.fg);
            }
        }

        if (n == 0) {
            if (!live) {
                g.text(240, 320, "MPD недоступен", 18, theme.dim, TF_CENTER);
                g.text(240, 350, "проверьте mpd.start", 12, theme.dim,
                       TF_CENTER);
                g.text(240, 376, "нажмите, чтобы повторить", 11, theme.dim,
                       TF_CENTER);
            } else if (state == LIB_LOADING) {
                g.text(240, 320, "Обновление библиотеки…", 15, theme.dim,
                       TF_CENTER);
                g.text(240, 350, "один проход listallinfo", 11, theme.dim,
                       TF_CENTER);
            } else {
                g.text(240, 320, "В библиотеке нет музыки", 15, theme.dim,
                       TF_CENTER);
                g.text(240, 350, "/media/sd/Music", 12, theme.dim, TF_CENTER);
                g.text(240, 400, "ОБНОВИТЬ БАЗУ", 11, theme.accent, TF_CENTER);
                if (!m.library_error().empty()) {
                    std::string e = m.library_error();
                    g.text(240, 440, g.fit(e, 11, 440), 11, theme.dim,
                           TF_CENTER);
                }
            }
        }
    }

    void draw_row(Gfx &g, int y, const LibraryAlbum &a, int index) {
        if (y < LIST_TOP) {
            // Partially scrolled row: only the visible bottom part is drawn.
        }
        g.rect(20, y + 8, 64, 64, theme.art);
        std::string key = cover_key(a.artist, a.album, a.uri);
        const CoverImage *art = key.empty() ? nullptr : mpd_client().cover(key, 96);
        if (art && art->ok())
            art->blit(g.cv.px.data(), g.cv.w, g.cv.h, 20, y + 8, 64);
        else
            icon(g, "music", 40, y + 28, 24, theme.note);

        g.text(96, y + 17, g.fit(a.album, 16, 300), 16, theme.fg);

        std::string sub = a.artist.empty() ? "Неизвестный исполнитель" : a.artist;
        if (!a.year.empty()) sub += " · " + a.year;
        if (!a.tracks.empty()) {
            sub += " · " + ru_count((long)a.tracks.size(), "трек", "трека", "треков");
        }
        g.text(96, y + 43, g.fit(sub, 12, 300), 12, theme.dim);

        if (a.duration > 0)
            g.text(456, y + 43, fmt_time(a.duration), 12, theme.dim, TF_RIGHT);

        g.hline(0, y + ROW_H - 1, 480, theme.line2);
        (void)index;
    }

    bool tap(int x, int y) override {
        MpdClient &m = mpd_client();
        if (action_track_ >= 0) {
            int top = 800 - 3 * 48;
            if (y < top) { action_track_ = -1; return true; }
            int act = (y - top) / 48, track = action_track_;
            action_track_ = -1;
            if (track >= 0 && track < (int)m.search_results().size()) {
                const std::string uri = m.search_results()[track].file;
                if (act == 0) { m.play_uri(uri); app.replace("player"); }
                else if (act == 1) { m.queue_next(uri); app.toast("Будет следующим"); }
                else { m.queue_add(uri); app.toast("Добавлено в очередь"); }
            }
            return true;
        }

        if (keyboard_open_ && y >= 512) {
            InputEvent e = keyboard_.hit(x, y);
            if (e.action == InputAction::Character) filter_.insert(e.codepoint);
            else if (e.action == InputAction::Space) filter_.insert(' ');
            else if (e.action == InputAction::Backspace) filter_.backspace();
            else if (e.action == InputAction::Cancel || e.action == InputAction::Enter)
                keyboard_open_ = false;
            scroll_ = saved_scroll_ = 0;
            if (filter_.text().size() < 2) { submitted_query_.clear(); pending_query_.clear(); }
            return true;
        }

        if (x < 64 && y < HEAD_H) {          // back
            app.back();
            return true;
        }

        if (y >= 140 && y < 188) {
            if (x >= 400 && !filter_.text().empty()) {
                filter_.clear(); scroll_ = saved_scroll_ = 0; submitted_query_.clear(); pending_query_.clear();
            } else keyboard_open_ = true;
            return true;
        }

        if (y >= TOOL_Y && y < TOOL_Y + TOOL_H) {
            if (x >= 220 && x < 340) { app.push("playlists"); return true; }
            if (x >= 340) {                  // ОБНОВИТЬ
                if (!m.connected()) {
                    m.retry_now();
                    app.toast("Переподключаюсь…");
                } else {
                    m.library_rebuild();
                    app.toast("Обновление базы MPD…");
                }
                return true;
            }
            if (x < 220) {                   // ИГРАТЬ ВСЁ
                if (!m.connected()) {
                    app.toast("MPD недоступен");
                } else if (m.albums().empty()) {
                    if (m.library_state() == LIB_LOADING)
                        app.toast("Библиотека ещё не готова");
                    else
                        app.toast("В библиотеке нет музыки");
                } else {
                    m.play_all();
                    app.toast("Играю всю библиотеку");
                    app.replace("player");
                }
                return true;
            }
            return true;
        }

        if (y >= (keyboard_open_ ? 216 : 188) && y < (keyboard_open_ ? 512 : 800)) {
            const int tap_pixel = scroll_ + (y - (keyboard_open_ ? 216 : 188));
            if (!m.connected()) {            // tap = retry now
                m.retry_now();
                app.toast("Переподключаюсь…");
                return true;
            }
            if (active_search(m)) {
                const int count = (int)m.search_results().size();
                if (tap_pixel >= 40 && tap_pixel < 40 + count * 64) {
                    const int track = (tap_pixel - 40) / 64;
                    m.play_uri(m.search_results()[track].file);
                    app.replace("player");
                    return true;
                }
                if (tap_pixel < 40 + count * 64) return true;
            }
            int idx = (tap_pixel - (active_search(m) ? 40 + (int)m.search_results().size() * 64 : 0)) / ROW_H;
            if (idx < 0) return true;
            int actual = -1, filtered = 0;
            for (int i = 0; i < (int)m.albums().size(); i++) {
                if (!matches(m.albums()[i])) continue;
                if (filtered++ == idx) { actual = i; break; }
            }
            if (actual >= 0) {
                const std::string name = m.albums()[actual].album;
                m.play_album(actual);
                std::string msg = "Играю " + name;
                app.toast(msg.c_str());
                app.replace("player");
                return true;
            }
            if (m.albums().empty()) {        // empty state action
                m.library_rebuild();
                app.toast("Обновление базы MPD…");
            }
            return true;
        }
        return false;
    }

    bool longtap(int x, int y) override {
        (void)x;
        MpdClient &m = mpd_client();
        if (!active_search(m) || y < (keyboard_open_ ? 216 : 188)) return false;
        int pixel = scroll_ + y - (keyboard_open_ ? 216 : 188) - 40;
        int track = pixel / 64;
        if (pixel < 0 || track < 0 || track >= (int)m.search_results().size()) return false;
        action_track_ = track;
        return true;
    }

    bool drag(int x, int y, int dx, int dy) override {
        (void)x;
        (void)dx;
        if (keyboard_open_ || y < 188) return false;
        MpdClient &m = mpd_client();
        int n = 0;
        for (const LibraryAlbum &a : m.albums()) if (matches(a)) n++;
        int content = n * ROW_H;
        if (active_search(m)) content += 40 + (int)m.search_results().size() * 64;
        const int maxs = std::max(0, content - (800 - (keyboard_open_ ? 216 : 188)));
        if (maxs <= 0) return false;
        int before = scroll_;
        scroll_ -= dy;
        if (scroll_ < 0) scroll_ = 0;
        if (scroll_ > maxs) scroll_ = maxs;
        saved_scroll_ = scroll_;
        return scroll_ != before;
    }

    bool key(int ksym, bool down) override {
        if (!down) return false;
        MpdClient &m = mpd_client();

        int step = 0;
        if (ksym == XF86XK_AudioRaiseVolume) step = 3;
        else if (ksym == XF86XK_AudioLowerVolume) step = -3;

        if (step != 0) {
            if (!m.connected()) {
                app.toast("MPD недоступен");
                return true;
            }
            int v = m.status().volume;
            if (v < 0) v = 50;
            v += step;
            if (v < 0) v = 0;
            if (v > 100) v = 100;
            m.setvol(v);
            char buf[24];
            std::snprintf(buf, sizeof(buf), "Громкость %d%%", v);
            app.toast(buf, 1500);
            return true;
        }

        if (ksym == XF86XK_AudioPlay || ksym == XF86XK_AudioPause) {
            if (m.connected() && m.has_song()) m.toggle();
            return true;
        }
        if (ksym == XF86XK_AudioNext) {
            if (m.connected() && m.has_song()) m.next();
            return true;
        }
        if (ksym == XF86XK_AudioPrev) {
            if (m.connected() && m.has_song()) m.previous();
            return true;
        }
        return false;
    }
};

} // namespace

ScreenView *make_library() { return new Library(); }
