// S2 "Сеть" — Wi-Fi state from the supervisor, scan, saved networks and
// connecting through wpa_cli. No NetworkManager, no shell strings with user
// data: the connection logic lives in wifi_connect.cpp and calls wpa_cli via
// fork/exec argv.
//
// The screen only reads files in draw(); commands and file reads happen in
// the constructor, on_show(), tick() or tap().
#include "graphite.h"
#include "input.h"
#include "wifi_connect.h"

#include <X11/keysym.h>
#include <X11/XF86keysym.h>
#include <X11/XKBlib.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <ctime>
#include <string>
#include <vector>
#include <algorithm>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>

namespace {

using wificonnect::Security;
using wificonnect::ScanEntry;
using wificonnect::SavedNetwork;

bool hit(int x, int y, int rx, int ry, int rw, int rh) {
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' '))
        s.pop_back();
    size_t p = 0;
    while (p < s.size() && s[p] == ' ') p++;
    return s.substr(p);
}

std::string rd(const std::string &path) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return std::string();
    char b[256];
    std::string out;
    if (std::fgets(b, sizeof(b), f)) out = trim(b);
    std::fclose(f);
    return out;
}

std::string read_file(const std::string &path, size_t max = 64 * 1024) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return std::string();
    std::string out;
    char b[4096];
    size_t n = 0;
    while ((n = std::fread(b, 1, sizeof(b), f)) > 0) {
        size_t take = std::min(n, max - out.size());
        if (take) out.append(b, take);
        if (out.size() >= max) break;
    }
    std::fclose(f);
    return out;
}

bool wifi_iface() { return access("/sys/class/net/wlan0", F_OK) == 0; }

bool wifi_is_up() {
    if (!wifi_iface()) return false;
    std::string f = rd("/sys/class/net/wlan0/flags");
    if (f.empty()) return false;
    unsigned flags = (unsigned)std::strtoul(f.c_str(), nullptr, 0);
    return (flags & 1u) != 0;
}

std::string dbm_text(int dbm) {
    if (dbm < 0) return "−" + std::to_string(-dbm) + " dBm";
    return std::to_string(dbm) + " dBm";
}

std::string sec_text(long s) {
    if (s < 0) s = 0;
    if (s < 60) return std::to_string(s) + " с";
    if (s < 3600) return std::to_string(s / 60) + " мин";
    return std::to_string(s / 3600) + " ч";
}

// Physical X keyboard -> UTF-8, same rules as files.cpp (ASCII, Latin-1,
// Cyrillic legacy keysyms, OSK unicode keysyms).
unsigned keysym_cp(unsigned long ks) {
    if (ks >= 0x20 && ks <= 0x7E) return (unsigned)ks;
    if (ks >= 0xA0 && ks <= 0xFF) return (unsigned)ks;
    if ((ks & 0xFF000000ul) == 0x01000000ul) return (unsigned)(ks & 0xFFFFFFul);
    if (ks == 0x06A3) return 0x0451;
    if (ks == 0x06B3) return 0x0401;
    static const unsigned low[32] = {
        0x044E, 0x0430, 0x0431, 0x0446, 0x0434, 0x0435, 0x0444, 0x0433,
        0x0445, 0x0438, 0x0439, 0x043A, 0x043B, 0x043C, 0x043D, 0x043E,
        0x043F, 0x044F, 0x0440, 0x0441, 0x0442, 0x0443, 0x0436, 0x0432,
        0x044C, 0x044B, 0x0437, 0x0448, 0x044D, 0x0449, 0x0447, 0x044A};
    if (ks >= 0x06C0 && ks <= 0x06DF) return low[ks - 0x06C0];
    if (ks >= 0x06E0 && ks <= 0x06FF) return low[ks - 0x06E0] - 0x20;
    return 0;
}

unsigned shifted_cp(unsigned long ks, unsigned cp, bool shift_hint) {
    if (!app.dpy || (ks & 0xFF000000ul) == 0x01000000ul) return cp;
    bool shift = shift_hint;
    if (!shift) {
        char keys[32];
        if (XQueryKeymap(app.dpy, keys)) {
            KeyCode sl = XKeysymToKeycode(app.dpy, XK_Shift_L);
            KeyCode sr = XKeysymToKeycode(app.dpy, XK_Shift_R);
            if (sl > 0 && (keys[sl / 8] & (1 << (sl % 8)))) shift = true;
            if (sr > 0 && (keys[sr / 8] & (1 << (sr % 8)))) shift = true;
        }
    }
    if (!shift) return cp;
    KeyCode kc = XKeysymToKeycode(app.dpy, (KeySym)ks);
    if (!kc) return cp;
    KeySym s = XkbKeycodeToKeysym(app.dpy, kc, 0, 1);
    unsigned c2 = keysym_cp((unsigned long)s);
    return c2 ? c2 : cp;
}

std::string masked_text(const std::string &s) {
    size_t chars = 0;
    for (unsigned char c : s)
        if ((c & 0xC0) != 0x80) chars++;
    if (chars > 40) chars = 40;
    std::string out;
    for (size_t i = 0; i < chars; i++) out += "•";
    return out;
}

// ------------------------------------------------------- supervisor state

const char *state_path() {
    const char *e = std::getenv("GRAPHITE_WIFI_STATE");   // host preview
    return (e && *e) ? e : "/run/wifi-supervisor.state";
}

struct SupState {
    bool present = false;
    bool fresh = false;
    long ts = 0;
    long age = -1;
    bool iface_up = false;
    std::string wpa_state;
    std::string ssid;
    std::string bssid;
    std::string ip;
    std::string gw;
    int dns_ok = 0;
    std::string dns_server;
    int rssi = 0;
    bool has_rssi = false;
    int reconnects = 0;
    std::string last_error;
    long last_change = 0;
};

SupState read_sup_state() {
    SupState s;
    FILE *f = std::fopen(state_path(), "rb");
    if (!f) return s;
    s.present = true;
    char line[512];
    while (std::fgets(line, sizeof(line), f)) {
        std::string t = trim(line);
        size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        std::string k = t.substr(0, eq);
        std::string v = t.substr(eq + 1);
        if (k == "ts") s.ts = std::atol(v.c_str());
        else if (k == "iface_up") s.iface_up = v == "1";
        else if (k == "wpa_state") s.wpa_state = v;
        else if (k == "ssid") s.ssid = v;
        else if (k == "bssid") s.bssid = v;
        else if (k == "ip") s.ip = v;
        else if (k == "gw") s.gw = v;
        else if (k == "dns_ok") s.dns_ok = std::atoi(v.c_str());
        else if (k == "dns_server") s.dns_server = v;
        else if (k == "rssi_dbm") {
            s.rssi = std::atoi(v.c_str());
            s.has_rssi = s.rssi < 0;
        } else if (k == "reconnects") s.reconnects = std::atoi(v.c_str());
        else if (k == "last_error") s.last_error = v;
        else if (k == "last_change") s.last_change = std::atol(v.c_str());
    }
    std::fclose(f);
    long now = (long)time(nullptr);
    if (s.ts > 0) {
        s.age = now - s.ts;
        // chrony can step the clock back after boot; a state written a few
        // seconds "in the future" is still the current one.
        if (s.age < 0) s.age = 0;
    }
    s.fresh = s.ts > 0 && s.age >= 0 && s.age <= 45;  // supervisor writes every 20 s
    return s;
}

std::string wpa_ru(const std::string &st) {
    if (st == "COMPLETED") return "подключено";
    if (st == "SCANNING") return "поиск сети";
    if (st == "ASSOCIATING" || st == "ASSOCIATED" || st == "AUTHENTICATING" ||
        st == "4WAY_HANDSHAKE" || st == "GROUP_HANDSHAKE")
        return "соединение";
    if (st == "DISCONNECTED") return "нет связи";
    if (st == "INACTIVE") return "сеть не выбрана";
    if (st == "INTERFACE_DISABLED") return "интерфейс выключен";
    if (st == "STOPPED") return "supervisor остановлен";
    return st.empty() ? "—" : st;
}

// ---------------------------------------------------------------- ui kit

const char *kCtrl = "/run/wpa_supplicant_manual";
const char *kIface = "wlan0";

const char *scan_path() {
    const char *e = std::getenv("GRAPHITE_WIFI_SCAN");
    return (e && *e) ? e : "/tmp/wifi-scan.txt";
}

std::vector<std::string> wpa_argv(const std::vector<std::string> &args,
                                  bool plain) {
    std::vector<std::string> v;
    v.push_back("wpa_cli");
    if (!plain) {
        v.push_back("-p");
        v.push_back(kCtrl);
    }
    v.push_back("-i");
    v.push_back(kIface);
    for (const std::string &a : args) v.push_back(a);
    return v;
}

void button(Gfx &g, int x, int y, int w, int h, const char *label, bool accent) {
    g.rect(x, y, w, h, accent ? theme.accent : theme.surf2);
    if (!accent) g.frame(x, y, w, h, theme.line2);
    g.text(x + w / 2, y + 16, label, 13, accent ? theme.onacc : theme.fg,
           TF_CENTER);
}

void section(Gfx &g, int y, const char *label, const char *right) {
    ui_section(g, y, label);
    if (right && *right) g.text(456, y + 14, right, 11, theme.dim, TF_RIGHT);
}

void srow(Gfx &g, int y, const char *ic, const char *name, const std::string &sub,
          bool on) {
    icon(g, ic, 24, y + 16, 24, theme.dim);
    g.text(56, y + 7, g.fit(name, 16, 330), 16, theme.fg);
    g.text(56, y + 29, g.fit(sub, 12, 340), 12, theme.dim);
    ui_switch(g, 412, y + 16, on);
}

void kv(Gfx &g, int y, const char *k, const std::string &v, bool muted,
        bool first) {
    if (!first) g.hline(0, y, g.cv.w, theme.line2);
    g.text(24, y + 8, g.fit(k, 12, 150), 12, theme.dim);
    g.text(184, y + 5, g.fit(v, 16, 272), 16, muted ? theme.dim : theme.fg);
}

void save_key(const char *k, const char *v) {
    if (!settings_save_key(k, v)) app.toast("Состояние изменено, настройка не сохранена");
}

// ------------------------------------------------------------- geometry

constexpr int kSwitchY = 96;
constexpr int kRowH = 40;
constexpr int kMetaY = 424;
constexpr int kErrY = 440;
constexpr int kScanSectionY = 458;
constexpr int kScanBtnY = 486;
constexpr int kListY = 538;
constexpr int kNetRowH = 52;
constexpr int kEmptyListH = 140;

enum class Mode { Normal, ConfirmOpen, Password, Hidden, Progress, Result };

struct Wifi : ScreenView {
    SupState sup;
    std::string mac;
    unsigned last_state_read = 0;

    bool off_armed = false;
    pid_t act_pid = -1;
    int act_kind = 0;
    unsigned act_started = 0;
    std::string prev_wifi = "1";   // restored when the action fails

    std::vector<ScanEntry> nets;
    bool scanning = false;
    bool scan_done = false;
    pid_t scan_pid = -1;
    int scan_rc = 0;
    unsigned scan_started = 0;
    unsigned scan_checked = 0;
    unsigned scan_finished = 0;
    std::string scan_err;

    std::vector<SavedNetwork> saved;
    wificonnect::Command saved_cmd;
    bool saved_busy = false;
    bool saved_plain = false;
    bool saved_from_env = false;
    bool saved_error = false;
    unsigned saved_refresh_at = 0;

    std::string env_status_ssid;
    bool env_status_ok = false;

    wificonnect::Connector conn;
    bool conn_handled = true;

    Mode mode = Mode::Normal;
    bool demo = false;
    bool demo_progress = false;
    std::string demo_stage;

    std::string pending_ssid;
    Security pending_security = Security::Unknown;
    bool pending_saved = false;

    TextField ssid_field{64};
    TextField pass_field{240};
    KbModel keyboard;
    bool show_pass = false;
    int active_field = 2;     // 1 = SSID, 2 = password
    bool shift_held = false;

    std::string result_title;
    std::string result_detail;
    std::string result_hint;

    int forget_armed = -1;
    int forget_id = -1;
    int forget_stage = 0;
    bool forget_plain = false;
    wificonnect::Command forget_cmd;

    Wifi() {
        mac = rd("/sys/class/net/wlan0/address");
        sup = read_sup_state();
        load_env_files();
        setup_demo();
    }

    ~Wifi() override { clear_secret(); }

    void on_show() override {
        sup = read_sup_state();
        last_state_read = 0;
        load_env_files();
        if (!std::getenv("GRAPHITE_WIFI_NETWORKS")) saved_refresh_at = 0;
        if (!demo) {
            if (mode == Mode::Result)
                close_modal();
            else if (mode == Mode::Password || mode == Mode::Hidden)
                close_modal();
            else if (mode == Mode::Progress && !conn.active())
                close_modal();
        }
        if (mode == Mode::Normal) {
            const char *sc = std::getenv("GRAPHITE_WIFI_SCROLL");
            if (sc && *sc) scroll_y = std::atoi(sc);
        }
    }

    const char *id() const override { return "set-wifi"; }
    bool scrollable() const override { return true; }

    bool iface_on() const { return sup.fresh ? sup.iface_up : wifi_is_up(); }

    bool scroll_gesture_excluded(int, int) const override {
        return mode != Mode::Normal;
    }

    // -------------------------------------------------------------- layout
    int list_bottom() const {
        return kListY + (nets.empty() ? kEmptyListH : (int)nets.size() * kNetRowH);
    }
    int saved_section_y() const { return list_bottom() + 20; }
    int saved_first_y() const { return saved_section_y() + 28; }
    int saved_bottom() const {
        return saved.empty() ? saved_first_y() + 36
                             : saved_first_y() + (int)saved.size() * kNetRowH;
    }
    int other_y() const { return saved_bottom() + 20; }
    int content_height(int) const override { return other_y() + 90; }

    // ------------------------------------------------------------- env/demo
    void load_env_files() {
        const char *sp = std::getenv("GRAPHITE_WIFI_SCAN");
        if (sp && *sp) {
            std::string t = read_file(sp);
            if (!t.empty()) {
                nets = wificonnect::parse_scan(t);
                scan_err.clear();
                if (app.now) scan_finished = app.now;
            }
        }
        const char *np = std::getenv("GRAPHITE_WIFI_NETWORKS");
        if (np && *np) {
            saved = wificonnect::parse_list_networks(read_file(np));
            saved_from_env = true;
            saved_error = false;
        }
        const char *tp = std::getenv("GRAPHITE_WIFI_STATUS");
        if (tp && *tp) {
            wificonnect::WpaStatus st =
                wificonnect::parse_status(read_file(tp));
            env_status_ssid = st.ssid;
            env_status_ok = st.wpa_state == "COMPLETED";
        }
    }

    const SavedNetwork *find_saved(const std::string &ssid) const {
        for (const SavedNetwork &n : saved)
            if (n.ssid == ssid) return &n;
        return nullptr;
    }

    std::string current_ssid() const {
        if (sup.fresh && sup.wpa_state == "COMPLETED" && !sup.ssid.empty())
            return sup.ssid;
        if (env_status_ok && !env_status_ssid.empty()) return env_status_ssid;
        for (const SavedNetwork &n : saved)
            if (n.current) return n.ssid;
        return std::string();
    }

    bool is_current(const std::string &ssid) const {
        std::string c = current_ssid();
        return !c.empty() && c == ssid;
    }

    void setup_demo() {
        const char *d = std::getenv("GRAPHITE_WIFI_DEMO");
        if (!d || !*d) return;
        demo = true;
        scroll_y = 0;
        std::string v = d;
        if (v == "password" || v == "password-shown") {
            std::string ssid;
            for (const ScanEntry &n : nets)
                if (n.security != Security::Open &&
                    wificonnect::can_connect(n.security)) {
                    ssid = n.ssid;
                    break;
                }
            if (ssid.empty()) ssid = "Neighbor";
            pending_ssid = ssid;
            pending_security = Security::Wpa2Psk;
            pending_saved = find_saved(ssid) != nullptr;
            const char *p = std::getenv("GRAPHITE_WIFI_DEMO_PASS");
            pass_field.set_text(p && *p ? p : "hunter2!");
            show_pass = v == "password-shown";
            active_field = 2;
            mode = Mode::Password;
        } else if (v == "other") {
            ssid_field.set_text("Hidden-AP");
            const char *p = std::getenv("GRAPHITE_WIFI_DEMO_PASS");
            pass_field.set_text(p && *p ? p : "secret123");
            show_pass = false;
            active_field = 2;
            mode = Mode::Hidden;
        } else if (v == "confirm") {
            std::string ssid;
            for (const ScanEntry &n : nets)
                if (n.security == Security::Open) {
                    ssid = n.ssid;
                    break;
                }
            pending_ssid = ssid.empty() ? "Cafe-Guest" : ssid;
            pending_security = Security::Open;
            mode = Mode::ConfirmOpen;
        } else if (v == "error") {
            result_title = "Не удалось подключиться";
            result_detail = "неверный пароль";
            result_hint = "Проверьте пароль и попробуйте снова.";
            mode = Mode::Result;
        } else if (v == "progress") {
            demo_progress = true;
            demo_stage = "подключаюсь…";
            pending_ssid = "Neighbor";
            mode = Mode::Progress;
        } else if (v == "forget") {
            for (const SavedNetwork &n : saved)
                if (n.current) forget_armed = n.id;
        }
        const char *sc = std::getenv("GRAPHITE_WIFI_SCROLL");
        if (sc && *sc && mode == Mode::Normal) scroll_y = std::atoi(sc);
    }

    // ------------------------------------------------------------- secrets
    void clear_secret() {
        std::string zeros(pass_field.text().size(), '\0');
        pass_field.set_text(zeros);
        pass_field.clear();
        show_pass = false;
    }

    void close_modal() {
        clear_secret();
        ssid_field.clear();
        mode = Mode::Normal;
        active_field = 2;
    }

    // ---------------------------------------------------------------- scan
    void start_scan() {
        if (!wifi_iface()) { app.toast("Wi-Fi: wlan0 не найден"); return; }
        if (!iface_on()) { app.toast("Wi-Fi выключен"); return; }
        if (scanning) return;

        scan_err.clear();
        nets.clear();
        scan_done = false;
        scan_finished = 0;
        scan_rc = 0;
        const char *path = scan_path();
        ::unlink(path);
        scan_pid = fork();
        if (scan_pid == 0) {
            int fd = ::open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (fd < 0) _exit(127);
            dup2(fd, STDOUT_FILENO);
            dup2(fd, STDERR_FILENO);
            if (fd > STDERR_FILENO) close(fd);
            execlp("iwlist", "iwlist", "wlan0", "scan", (char *)nullptr);
            _exit(127);
        }
        if (scan_pid < 0) {
            scan_pid = -1;
            scan_err = "не удалось запустить iwlist";
            return;
        }
        scanning = true;
        scan_started = app.now ? app.now : 1;
        scan_checked = scan_started;
    }

    unsigned scan_age(unsigned now) const {
        if (!scan_finished || now < scan_finished) return 0;
        unsigned s = (now - scan_finished) / 1000;
        return s ? s : 1;
    }

    std::string scan_right(unsigned now) const {
        if (scanning) return "ИДЁТ";
        if (!nets.empty()) {
            std::string r = std::to_string(nets.size());
            if (nets.size() == 1) r += " СЕТЬ";
            else if (nets.size() < 5) r += " СЕТИ";
            else r += " СЕТЕЙ";
            unsigned a = scan_age(now);
            if (a) r += " · " + std::to_string(a) + " С НАЗАД";
            return r;
        }
        if (!scan_err.empty()) return "ОШИБКА";
        return "—";
    }

    // ------------------------------------------------------- saved networks
    void start_saved(bool plain, unsigned now) {
        if (saved_cmd.running()) return;
        if (!saved_cmd.start(wpa_argv({"list_networks"}, plain), 4000, now, "")) {
            saved_busy = false;
            saved_error = true;
            saved_refresh_at = now ? now : 1;
            return;
        }
        saved_plain = plain;
        saved_busy = true;
        saved_refresh_at = now ? now : 1;
    }

    void poll_saved(unsigned now) {
        if (saved_from_env) return;
        if (saved_cmd.running()) {
            saved_cmd.poll(now);
            if (saved_cmd.running()) return;
        }
        if (!saved_busy) {
            if (saved_refresh_at == 0 || now - saved_refresh_at >= 20000)
                start_saved(false, now);
            return;
        }
        saved_busy = false;
        bool ok = !saved_cmd.timed_out() && saved_cmd.exit_code() == 0;
        if (!ok && !saved_plain) {
            start_saved(true, now);
            return;
        }
        if (ok) {
            saved = wificonnect::parse_list_networks(saved_cmd.output());
            saved_error = false;
        } else {
            saved_error = true;
        }
    }

    // -------------------------------------------------------------- forget
    void start_forget(int id, unsigned now) {
        if (demo) { app.toast("демо-режим"); return; }
        if (forget_id >= 0) { app.toast("Подождите: сеть забывается"); return; }
        forget_id = id;
        forget_stage = 0;
        forget_plain = false;
        forget_cmd.clear();
        forget_cmd.start(wpa_argv({"remove_network", std::to_string(id)}, false),
                         4000, now, "");
    }

    void poll_forget(unsigned now) {
        if (forget_id < 0) return;
        if (forget_cmd.running()) {
            forget_cmd.poll(now);
            return;
        }
        bool ok = !forget_cmd.timed_out() && forget_cmd.exit_code() == 0;
        if (forget_stage == 0) {
            if (!ok && !forget_plain) {
                forget_plain = true;
                forget_cmd.start(
                    wpa_argv({"remove_network", std::to_string(forget_id)}, true),
                    4000, now, "");
                return;
            }
            if (!ok) {
                bool cfg_ok = wificonnect::secure_config_file();
                app.toast(cfg_ok ? "Не удалось забыть сеть"
                                 : "Не удалось забыть сеть · права конфига не исправлены");
                forget_id = -1;
                return;
            }
            forget_stage = 1;
            forget_cmd.start(wpa_argv({"save_config"}, forget_plain), 5000, now,
                             "");
            return;
        }
        bool cfg_ok = wificonnect::secure_config_file();
        int gone = forget_id;
        saved.erase(std::remove_if(saved.begin(), saved.end(),
                                   [gone](const SavedNetwork &n) {
                                       return n.id == gone;
                                   }),
                    saved.end());
        forget_id = -1;
        forget_armed = -1;
        saved_refresh_at = 0;
        if (!saved_from_env) {
            saved_cmd.cancel();
            saved_busy = false;
            start_saved(false, now);
        }
        if (!ok)
            app.toast("Сеть забыта, но конфиг не сохранён");
        else if (!cfg_ok)
            app.toast("Сеть забыта · права конфига не исправлены");
        else
            app.toast("Сеть забыта");
        last_state_read = 0;
    }

    // ------------------------------------------------------------- connect
    bool state_ready() const { return wifi_iface() && iface_on(); }

    void start_connect(const std::string &ssid, Security sec, bool hidden,
                       const std::string &pass, unsigned now) {
        if (demo) { app.toast("демо-режим"); return; }
        if (!state_ready()) {
            app.toast("Wi-Fi выключен или нет supervisor");
            return;
        }
        conn.reset();
        conn_handled = false;
        if (!conn.begin(ssid, sec, hidden, pass, now)) {
            app.toast("Подключение уже идёт");
            return;
        }
        clear_secret();
        ssid_field.clear();
        mode = Mode::Progress;
    }

    void submit_current(unsigned now) {
        if (mode == Mode::ConfirmOpen) {
            start_connect(pending_ssid, pending_security, false, std::string(),
                          now);
            return;
        }
        if (mode == Mode::Password) {
            std::string p = pass_field.text();
            if (p.empty() && !pending_saved) {
                app.toast("Введите пароль");
                return;
            }
            if (!p.empty() && !wificonnect::passphrase_ok(p)) {
                wificonnect::wipe(p);
                app.toast("Пароль: 8–63 символа или 64 hex");
                return;
            }
            start_connect(pending_ssid, pending_security, false, p, now);
            wificonnect::wipe(p);
            return;
        }
        if (mode == Mode::Hidden) {
            std::string ssid = ssid_field.text();
            if (ssid.empty()) {
                app.toast("Введите имя сети");
                return;
            }
            std::string p = pass_field.text();
            if (!p.empty() && !wificonnect::passphrase_ok(p)) {
                wificonnect::wipe(p);
                app.toast("Пароль: 8–63 символа или 64 hex");
                return;
            }
            Security sec = p.empty() ? Security::Open : Security::Wpa2Psk;
            start_connect(ssid, sec, true, p, now);
            wificonnect::wipe(p);
        }
    }

    void handle_outcome() {
        wificonnect::Connector::Outcome o = conn.outcome();
        conn.reset();
        conn_handled = true;
        mode = Mode::Normal;
        if (o.result == wificonnect::Connector::Result::Connected) {
            if (o.detail.find("не сохранён") != std::string::npos)
                app.toast(o.detail.c_str());
            else if (o.detail == "уже подключено")
                app.toast("Эта сеть уже подключена");
            else
                app.toast("Wi-Fi подключён");
            saved_refresh_at = 0;
            last_state_read = 0;
            return;
        }
        if (o.result == wificonnect::Connector::Result::Cancelled) {
            app.toast("Отмена · прежняя сеть восстановлена");
            saved_refresh_at = 0;
            last_state_read = 0;
            return;
        }
        result_fail(o.result);
        result_detail = o.detail;
        mode = Mode::Result;
    }

    void result_fail(wificonnect::Connector::Result r) {
        using R = wificonnect::Connector::Result;
        switch (r) {
        case R::AuthFailed:
            result_title = "Неверный пароль";
            result_hint = "Проверьте пароль и попробуйте снова.";
            break;
        case R::Unsupported:
            result_title = "Не поддерживается";
            result_hint = "Этот тип защиты пока не поддерживается.";
            break;
        case R::Unavailable:
            result_title = "Wi-Fi недоступен";
            result_hint = "Включите Wi-Fi и проверьте supervisor.";
            break;
        case R::Timeout:
            result_title = "Сеть не отвечает";
            result_hint = "Проверьте сигнал и повторите попытку.";
            break;
        case R::NotFound:
            result_title = "Сеть не найдена";
            result_hint = "Сеть пропала из зоны или скрыта.";
            break;
        default:
            result_title = "Не удалось подключиться";
            result_hint = "Прежняя сеть восстановлена.";
            break;
        }
    }

    // ------------------------------------------------------------ action
    static bool service_installed() { return access("/etc/init.d/wifi", F_OK) == 0; }

    void run_action(bool start, unsigned now) {
        if (act_pid > 0) { app.toast("Wi-Fi: операция уже идёт"); return; }
        if (!service_installed()) {
            app.toast("Wi-Fi: сервис не установлен · sh install.sh");
            return;
        }
        // Persist first: wifi.initd skips the supervisor while wifi=0, so the
        // key must say 1 before `rc-service wifi start` (and 0 before stop, so
        // the state survives a reboot).
        prev_wifi = cfg.get("wifi", "1");
        save_key("wifi", start ? "1" : "0");

        std::string rc = access("/sbin/rc-service", X_OK) == 0 ? "/sbin/rc-service"
                                                              : "rc-service";
        std::string cmd = "exec " + rc + (start ? " wifi start" : " wifi stop");
        act_pid = fork();
        if (act_pid == 0) {
            execl("/bin/sh", "sh", "-c", cmd.c_str(), (char *)nullptr);
            _exit(127);
        }
        if (act_pid < 0) {
            act_pid = -1;
            save_key("wifi", prev_wifi.c_str());
            app.toast("Wi-Fi: не удалось запустить команду");
            return;
        }
        act_kind = start ? 1 : 2;
        act_started = now ? now : 1;
    }

    void toggle_wifi(unsigned now) {
        if (act_pid > 0) { app.toast("Wi-Fi: операция уже идёт"); return; }
        if (!iface_on()) {
            off_armed = false;
            run_action(true, now);
            return;
        }
        if (!off_armed) {
            off_armed = true;
            app.toast("Ещё один тап — выключить Wi-Fi (SSH по Wi-Fi оборвётся)");
            return;
        }
        off_armed = false;
        run_action(false, now);
    }

    // ---------------------------------------------------------------- tick
    void poll_action(unsigned now) {
        if (act_pid <= 0) return;
        int st = 0;
        pid_t r = waitpid(act_pid, &st, WNOHANG);
        if (r == act_pid) {
            bool ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
            int kind = act_kind;
            act_pid = -1;
            act_kind = 0;
            if (ok) {
                app.toast(kind == 1 ? "Wi-Fi включён" : "Wi-Fi выключен");
            } else {
                // The key was written before the action; the radio did not
                // follow it, so keep settings in step with reality.
                save_key("wifi", prev_wifi.c_str());
                app.toast(kind == 1 ? "Wi-Fi: не удалось включить"
                                    : "Wi-Fi: не удалось выключить");
            }
            sup = read_sup_state();
            last_state_read = now ? now : 1;
            saved_refresh_at = 0;
        } else if (now > act_started && now - act_started >= 50000) {
            kill(act_pid, SIGKILL);
            int st2 = 0;
            waitpid(act_pid, &st2, 0);
            act_pid = -1;
            act_kind = 0;
            save_key("wifi", prev_wifi.c_str());
            app.toast("Wi-Fi: таймаут операции");
        }
    }

    void poll_scan(unsigned now) {
        if (!scanning) return;
        if (!scan_done && scan_pid > 0) {
            int st = 0;
            pid_t r = waitpid(scan_pid, &st, WNOHANG);
            if (r == scan_pid) {
                scan_pid = -1;
                scan_done = true;
                scan_rc = st;
            }
        }
        if (now - scan_checked < 1000) return;
        scan_checked = now;
        if (!scan_done && now - scan_started >= 20000 && scan_pid > 0) {
            kill(scan_pid, SIGKILL);
            int st = 0;
            waitpid(scan_pid, &st, 0);
            scan_pid = -1;
            scan_done = true;
            scan_rc = -1;
        }
        if (!scan_done) return;
        std::string text = read_file(scan_path());
        nets = wificonnect::parse_scan(text);
        scanning = false;
        scan_finished = now ? now : 1;
        if (nets.empty()) {
            if (access(scan_path(), F_OK) != 0)
                scan_err = "iwlist: нет файла скана";
            else if (scan_rc == -1)
                scan_err = "iwlist: таймаут";
            else if (WIFEXITED(scan_rc) && WEXITSTATUS(scan_rc) != 0)
                scan_err = "iwlist: код " + std::to_string(WEXITSTATUS(scan_rc));
            else
                scan_err = "iwlist: сети не найдены";
        } else {
            scan_err.clear();
        }
    }

    void tick(unsigned now) override {
        if (last_state_read == 0 || now - last_state_read >= 2000) {
            last_state_read = now ? now : 1;
            sup = read_sup_state();
        }
        if (!nets.empty() && scan_finished == 0 && now) scan_finished = now;

        poll_action(now);
        poll_forget(now);
        poll_saved(now);
        poll_scan(now);

        if (!conn.active() && conn.outcome().done && !conn_handled) {
            handle_outcome();
        } else {
            conn.tick(now);
            if (!conn.active() && conn.outcome().done && !conn_handled)
                handle_outcome();
        }
        if (mode == Mode::Normal && conn.active()) mode = Mode::Progress;
    }

    bool animated() const override { return true; }

    // ---------------------------------------------------------------- draw
    void draw_net_rows(Gfx &g) {
        int y = kListY;
        for (size_t i = 0; i < nets.size(); i++) {
            const ScanEntry &n = nets[i];
            if (i) g.hline(0, y, g.cv.w, theme.line2);
            bool cur = is_current(n.ssid);
            icon(g, cur ? "check" : "wifi", 24, y + 14, 22,
                 cur ? theme.accent : theme.dim);
            g.text(56, y + 7, g.fit(n.ssid, 16, 320), 16, theme.fg);
            std::string sub = wificonnect::security_label(n.security);
            if (!wificonnect::can_connect(n.security))
                sub += " · не поддерживается";
            else if (cur)
                sub += " · подключено";
            g.text(56, y + 30, g.fit(sub, 12, 330), 12,
                   cur ? theme.accent : theme.dim);
            if (n.has_level)
                g.text(428, y + 9, dbm_text(n.level), 12, theme.dim, TF_RIGHT);
            y += kNetRowH;
        }
    }

    void draw_empty_list(Gfx &g) {
        g.rect(24, kListY, 432, kEmptyListH, theme.surf);
        icon(g, "search", 224, kListY + 20, 32, theme.dim);
        const char *title = scanning ? "СКАНИРОВАНИЕ…"
                                     : (scan_err.empty() ? "НЕТ РЕЗУЛЬТАТОВ СКАНА"
                                                         : "СЕТИ НЕ НАЙДЕНЫ");
        std::string sub = scanning ? "iwlist wlan0 scan"
                         : (scan_err.empty() ? "Запустите скан кнопкой выше"
                                             : scan_err);
        g.text(240, kListY + 64, title, 15, scanning ? theme.accent : theme.fg,
               TF_CENTER);
        g.text(240, kListY + 88, g.fit(sub, 11, 400), 11, theme.dim, TF_CENTER);
        unsigned a = scan_age(app.now);
        if (a && !scanning)
            g.text(240, kListY + 108,
                   ("обновлено " + std::to_string(a) + " с назад").c_str(), 11,
                   theme.dim, TF_CENTER);
    }

    void draw_saved(Gfx &g) {
        int y = saved_section_y();
        std::string right = saved.empty() ? "—" : std::to_string(saved.size());
        section(g, y, "СОХРАНЁННЫЕ", right.c_str());
        int ry = saved_first_y();
        if (saved.empty()) {
            g.text(24, ry, saved_error ? "нет данных от wpa_cli"
                                       : "нет сохранённых сетей",
                   12, theme.dim);
            return;
        }
        for (size_t i = 0; i < saved.size(); i++) {
            const SavedNetwork &n = saved[i];
            if (i) g.hline(0, ry, g.cv.w, theme.line2);
            icon(g, n.current ? "check" : "lock", 24, ry + 14, 22,
                 n.current ? theme.accent : theme.dim);
            g.text(56, ry + 7, g.fit(n.ssid.empty() ? "—" : n.ssid, 16, 260), 16,
                   theme.fg);
            std::string sub = "сохранена · тап — подключиться";
            if (n.current) sub = "активна · связь оборвётся при забывании";
            else if (n.temp_disabled) sub = "сохранена · тап — подключиться (была отключена)";
            else if (n.disabled) sub = "сохранена · тап — подключиться (отключена)";
            g.text(56, ry + 30, g.fit(sub, 12, 270), 12,
                   n.current ? theme.accent : theme.dim);
            bool armed = forget_armed == n.id;
            g.text(448, ry + 19, armed ? "ТОЧНО?" : "ЗАБЫТЬ", 11,
                   armed ? theme.accent : theme.dim, TF_RIGHT);
            ry += kNetRowH;
        }
    }

    void draw_status(Gfx &g) {
        const bool on = iface_on();
        // Show the last known values even if the supervisor paused (a scan can
        // keep the radio busy for a minute); the age line tells how old they
        // are. Only "no state file at all" blanks the rows.
        const bool have = sup.present;
        const long now_s = (long)time(nullptr);

        std::string sub;
        if (act_pid > 0) sub = "применяю настройку…";
        else if (conn.active()) sub = conn.stage();
        else if (!on) sub = "выключен · тап — включить";
        else if (!sup.present) sub = "нет данных от supervisor";
        else if (!sup.fresh) sub = "нет свежих данных · " + sec_text(sup.age);
        else if (sup.wpa_state == "COMPLETED" && !sup.ip.empty()) {
            sub = "подключено";
            if (!sup.ssid.empty()) sub += " · " + sup.ssid;
            if (sup.has_rssi) sub += " · " + dbm_text(sup.rssi);
        } else if (!sup.wpa_state.empty()) {
            sub = wpa_ru(sup.wpa_state);
            if (!sup.ip.empty()) sub += " · " + sup.ip;
        } else {
            sub = "нет данных от supervisor";
        }
        if (off_armed && act_pid <= 0)
            sub = "ещё тап — выключить · SSH по Wi-Fi оборвётся";

        srow(g, kSwitchY, "wifi", off_armed ? "Точно выключить Wi-Fi" : "Wi-Fi",
             sub, on);

        int y = ui_section(g, 152, "КАНАЛ");

        std::string iface = "—";
        if (have) iface = sup.iface_up ? "wlan0 · включён" : "wlan0 · выключен";
        kv(g, y, "ИНТЕРФЕЙС", iface, !(have && sup.iface_up), true);
        y += kRowH;

        std::string assoc = "—";
        if (have) {
            if (sup.wpa_state.empty()) assoc = "нет состояния";
            else if (sup.wpa_state == "COMPLETED") assoc = "подключено";
            else assoc = sup.wpa_state + " · " + wpa_ru(sup.wpa_state);
        }
        kv(g, y, "АССОЦИАЦИЯ", assoc, !(have && sup.wpa_state == "COMPLETED"), false);
        y += kRowH;

        std::string ipv4 = "—";
        if (have) ipv4 = sup.ip.empty() ? (sup.iface_up ? "нет адреса" : "—") : sup.ip;
        kv(g, y, "IPV4", ipv4, !(have && !sup.ip.empty()), false);
        y += kRowH;

        std::string gw = "—";
        if (have) {
            if (sup.gw.empty()) gw = sup.ip.empty() ? "—" : "нет";
            else gw = sup.gw == "direct" ? "напрямую" : sup.gw;
        }
        kv(g, y, "ШЛЮЗ", gw, !(have && !sup.gw.empty()), false);
        y += kRowH;

        std::string dns = "—";
        if (have) {
            if (sup.dns_server.empty()) dns = sup.dns_ok ? "настроен" : "нет сервера";
            else dns = sup.dns_server + (sup.dns_ok ? "" : " · не подтверждён");
        }
        kv(g, y, "DNS", dns, !(have && sup.dns_ok), false);
        y += kRowH;

        std::string netcell = "—";
        if (have) {
            if (sup.ssid.empty())
                netcell = sup.wpa_state == "COMPLETED" ? "SSID скрыт" : "—";
            else
                netcell = g.fit(sup.ssid, 16, 272);
        }
        kv(g, y, "СЕТЬ", netcell, !(have && !sup.ssid.empty()), false);

        std::string meta;
        if (!sup.present) {
            meta = "supervisor не запускался · rc-service wifi start";
        } else if (!sup.fresh) {
            meta = "нет данных от supervisor";
            if (sup.age > 0) meta += " · последние " + sec_text(sup.age) + " назад";
        } else if (act_pid > 0) {
            meta = "применяю настройку · ждите";
        } else {
            meta = "обновлено " + sec_text(sup.age) + " назад";
            if (sup.last_change > 0 && now_s >= sup.last_change)
                meta += " · стабильно " + sec_text(now_s - sup.last_change);
            meta += " · переподключений " + std::to_string(sup.reconnects);
        }
        g.text(24, kMetaY, g.fit(meta, 11, 432), 11, theme.dim);

        std::string err = "RNDIS остаётся доступен, если Wi-Fi выключить";
        bool has_err = have && !sup.last_error.empty();
        if (has_err) err = "ошибка: " + sup.last_error;
        g.text(24, kErrY, g.fit(err, 11, 432), 11, has_err ? theme.fg : theme.dim);
    }

    void draw(Gfx &g) override {
        ui_bg(g);
        ui_header(g, "Сеть", (std::string("WI-FI · ") + theme.code).c_str(),
                  mode == Mode::Normal);
        // Gfx clips against content y, so a normal 96..760 body would drop
        // everything below y=760 instead of shifting it. A tall bottom lets
        // the offset apply to all content; the footer strip below covers the
        // 760..800 overlap before the fixed footer text is drawn.
        g.begin_body(96, 4000, scroll_y);

        const unsigned now = app.now;
        draw_status(g);

        section(g, kScanSectionY, "СЕТИ", scan_right(now).c_str());
        g.rect(24, kScanBtnY, 432, 44, theme.surf);
        g.text(240, kScanBtnY + 13, scanning ? "СКАНИРУЮ…" : "СКАНИРОВАТЬ", 13,
               scanning ? theme.dim : theme.fg, TF_CENTER);

        if (nets.empty()) draw_empty_list(g);
        else draw_net_rows(g);

        draw_saved(g);

        int oy = other_y();
        g.rect(24, oy, 432, 48, theme.surf);
        g.text(240, oy + 15, "ДРУГАЯ СЕТЬ · СКРЫТЫЙ SSID", 13, theme.fg,
               TF_CENTER);
        g.text(24, oy + 60, "пароль не пишется в настройки и логи", 11, theme.dim);

        g.end_body();
        g.rect(0, 760, 480, 40, theme.bg);
        std::string foot = "WI-FI · WLAN0";
        if (!mac.empty()) foot += " · " + mac;
        g.text(24, 781, g.fit(foot, 11, 300), 11, theme.dim);
        g.text(456, 781, "ОПРОС · 20 С", 11, theme.dim, TF_RIGHT);

        draw_modal(g);
    }

    // -------------------------------------------------------------- modal
    void draw_field(Gfx &g, int x, int y, int w, int h, const std::string &value,
                    bool masked, bool active) {
        g.rect(x, y, w, h, theme.surf2);
        g.frame(x, y, w, h, active ? theme.accent : theme.line2);
        std::string shown = masked ? masked_text(value) : value;
        shown = g.fit(shown, 16, w - 24);
        g.text(x + 12, y + 16, shown, 16, theme.fg);
        if (active) {
            int cx = x + 12 + g.textw(shown, 16);
            if (cx < x + w - 8) g.rect(cx + 1, y + 12, 2, 22, theme.accent);
        }
    }

    void draw_eye(Gfx &g, int x, int y) {
        icon(g, show_pass ? "shield" : "lock", x + 8, y + 16, 18, theme.dim);
        g.text(x + 32, y + 19, show_pass ? "СКРЫТЬ" : "ПОКАЗАТЬ", 11, theme.fg);
    }

    void draw_modal(Gfx &g) {
        if (mode == Mode::Normal) return;
        if (mode == Mode::Password) {
            g.rect(20, 96, 440, 416, theme.bg);
            g.frame(20, 96, 440, 416, theme.line);
            g.text(40, 116, "Пароль Wi-Fi", 20, theme.fg, TF_BOLD);
            g.text(40, 150, g.fit(pending_ssid, 14, 400), 14, theme.dim);
            g.text(40, 184, "ПАРОЛЬ", 11, theme.dim);
            draw_field(g, 40, 202, 296, 52, pass_field.text(), !show_pass, true);
            draw_eye(g, 344, 202);
            const SavedNetwork *sn = find_saved(pending_ssid);
            bool saved_net = sn != nullptr;
            g.text(40, 266,
                   g.fit(saved_net
                             ? "уже сохранена · пустое поле — без смены пароля"
                             : "8–63 символа или 64 hex · не сохраняется",
                         11, 400),
                   11, theme.dim);
            g.text(40, 284, g.fit("пароль не пишется в настройки и логи", 11, 400),
                   11, theme.dim);
            button(g, 40, 436, 200, 48, "ПОДКЛЮЧИТЬСЯ", true);
            button(g, 256, 436, 184, 48, "ОТМЕНА", false);
            keyboard.draw(g);
            return;
        }
        if (mode == Mode::Hidden) {
            g.rect(20, 96, 440, 416, theme.bg);
            g.frame(20, 96, 440, 416, theme.line);
            g.text(40, 116, "Другая сеть", 20, theme.fg, TF_BOLD);
            g.text(40, 152, "ИМЯ СЕТИ (SSID)", 11, theme.dim);
            draw_field(g, 40, 170, 400, 52, ssid_field.text(), false,
                       active_field == 1);
            g.text(40, 236, "ПАРОЛЬ · пусто для открытой", 11, theme.dim);
            draw_field(g, 40, 254, 296, 52, pass_field.text(), !show_pass,
                       active_field == 2);
            draw_eye(g, 344, 254);
            g.text(40, 320, g.fit("скрытая сеть · scan_ssid 1", 11, 400), 11,
                   theme.dim);
            g.text(40, 338, g.fit("8–63 символа или 64 hex", 11, 400), 11,
                   theme.dim);
            button(g, 40, 436, 200, 48, "ПОДКЛЮЧИТЬСЯ", true);
            button(g, 256, 436, 184, 48, "ОТМЕНА", false);
            keyboard.draw(g);
            return;
        }
        if (mode == Mode::ConfirmOpen) {
            g.rect(20, 220, 440, 240, theme.bg);
            g.frame(20, 220, 440, 240, theme.line);
            g.text(40, 244, "Подключиться?", 20, theme.fg, TF_BOLD);
            g.text(40, 284, g.fit(pending_ssid, 16, 400), 16, theme.fg);
            g.text(40, 312, "Открытая сеть · без пароля", 12, theme.dim);
            button(g, 40, 396, 180, 48, "ОТМЕНА", false);
            button(g, 260, 396, 180, 48, "ПОДКЛЮЧИТЬСЯ", true);
            return;
        }
        if (mode == Mode::Progress) {
            g.rect(20, 220, 440, 240, theme.bg);
            g.frame(20, 220, 440, 240, theme.line);
            g.text(40, 244, "Подключение", 20, theme.fg, TF_BOLD);
            g.text(40, 280, g.fit(pending_ssid, 16, 400), 16, theme.fg);
            std::string stage = demo_progress ? demo_stage : conn.stage();
            g.text(40, 312, g.fit(stage, 13, 400), 13, theme.dim);
            g.text(40, 338, "Отмена вернёт прежнюю сеть", 11, theme.dim);
            button(g, 140, 380, 200, 48, "ОТМЕНА", false);
            return;
        }
        if (mode == Mode::Result) {
            g.rect(20, 180, 440, 272, theme.bg);
            g.frame(20, 180, 440, 272, theme.line);
            g.text(40, 204, g.fit(result_title, 20, 400), 20, theme.fg, TF_BOLD);
            g.text(40, 244, g.fit(result_detail, 15, 400), 15, theme.fg);
            g.text(40, 282, g.fit(result_hint, 12, 400), 12, theme.dim);
            button(g, 140, 384, 200, 48, "ЗАКРЫТЬ", true);
            return;
        }
    }

    // ------------------------------------------------------------ modal input
    bool keyboard_input(int x, int y) {
        InputEvent e = keyboard.hit(x, y);
        TextField &f = (mode == Mode::Hidden && active_field == 1) ? ssid_field
                                                                  : pass_field;
        switch (e.action) {
        case InputAction::Character: f.insert(e.codepoint); break;
        case InputAction::Space: f.insert(' '); break;
        case InputAction::Backspace: f.backspace(); break;
        case InputAction::DeleteForward: f.erase_forward(); break;
        case InputAction::Left: f.left(); break;
        case InputAction::Right: f.right(); break;
        case InputAction::Home: f.home(); break;
        case InputAction::End: f.end(); break;
        case InputAction::Enter: submit_current(app.now); break;
        case InputAction::Cancel: close_modal(); break;
        default: break;
        }
        return true;
    }

    bool tap_modal(int x, int y) {
        if (mode == Mode::Password) {
            if (y >= 512) return keyboard_input(x, y);
            if (hit(x, y, 344, 202, 112, 52)) {
                show_pass = !show_pass;
                return true;
            }
            if (hit(x, y, 40, 436, 200, 48)) {
                submit_current(app.now);
                return true;
            }
            if (hit(x, y, 256, 436, 184, 48)) {
                close_modal();
                return true;
            }
            return true;
        }
        if (mode == Mode::Hidden) {
            if (y >= 512) return keyboard_input(x, y);
            if (hit(x, y, 40, 170, 400, 52)) {
                active_field = 1;
                return true;
            }
            if (hit(x, y, 344, 254, 112, 52)) {
                show_pass = !show_pass;
                active_field = 2;
                return true;
            }
            if (hit(x, y, 40, 254, 296, 52)) {
                active_field = 2;
                return true;
            }
            if (hit(x, y, 40, 436, 200, 48)) {
                submit_current(app.now);
                return true;
            }
            if (hit(x, y, 256, 436, 184, 48)) {
                close_modal();
                return true;
            }
            return true;
        }
        if (mode == Mode::ConfirmOpen) {
            if (hit(x, y, 40, 396, 180, 48)) {
                close_modal();
                return true;
            }
            if (hit(x, y, 260, 396, 180, 48)) {
                submit_current(app.now);
                return true;
            }
            return true;
        }
        if (mode == Mode::Progress) {
            if (hit(x, y, 140, 380, 200, 48)) {
                if (demo_progress)
                    app.toast("демо-режим");
                else
                    conn.cancel(app.now);
                return true;
            }
            return true;
        }
        if (mode == Mode::Result) {
            if (hit(x, y, 140, 384, 200, 48)) {
                close_modal();
                return true;
            }
            return true;
        }
        return false;
    }

    // ---------------------------------------------------------------- input
    bool tap(int x, int y) override {
        if (mode != Mode::Normal) return tap_modal(x, y);
        if (hit(x, y, 0, 32, 64, 64)) { app.back(); return true; }
        if (hit(x, y, 0, kSwitchY, 480, 56)) {
            // Do not clear off_armed here: toggle_wifi() uses it to tell the
            // arming tap from the confirming one.
            toggle_wifi(app.now);
            return true;
        }
        if (hit(x, y, 24, kScanBtnY, 432, 44)) {
            off_armed = false;
            forget_armed = -1;
            start_scan();
            return true;
        }
        if (!nets.empty() && y >= kListY &&
            y < kListY + (int)nets.size() * kNetRowH) {
            size_t idx = (size_t)((y - kListY) / kNetRowH);
            if (idx < nets.size()) {
                const ScanEntry &n = nets[idx];
                forget_armed = -1;
                off_armed = false;
                if (!wificonnect::can_connect(n.security)) {
                    app.toast((std::string(wificonnect::security_label(n.security)) +
                               " не поддерживается").c_str());
                    return true;
                }
                pending_ssid = n.ssid;
                pending_security = n.security;
                pending_saved = find_saved(n.ssid) != nullptr;
                if (n.security == Security::Open) {
                    mode = Mode::ConfirmOpen;
                } else {
                    active_field = 2;
                    clear_secret();
                    mode = Mode::Password;
                }
                scroll_y = 0;
                return true;
            }
        }
        if (!saved.empty()) {
            int ry = saved_first_y();
            for (size_t i = 0; i < saved.size(); i++) {
                if (y >= ry && y < ry + kNetRowH) {
                    int id = saved[i].id;
                    off_armed = false;
                    if (x >= 336) {
                        // right side: forget (two taps)
                        if (forget_id >= 0) {
                            app.toast("Подождите: сеть забывается");
                            return true;
                        }
                        if (forget_armed == id) {
                            forget_armed = -1;
                            start_forget(id, app.now);
                        } else {
                            forget_armed = id;
                            app.toast(saved[i].current
                                          ? "Ещё тап — забыть текущую сеть, связь оборвётся"
                                          : "Ещё тап — забыть сеть");
                        }
                        return true;
                    }
                    // left side: connect with the saved credentials, no prompt
                    forget_armed = -1;
                    if (!saved[i].current) {
                        const ScanEntry *se = nullptr;
                        for (const ScanEntry &n : nets)
                            if (n.ssid == saved[i].ssid) { se = &n; break; }
                        Security sec = se ? se->security : Security::Wpa2Psk;
                        start_connect(saved[i].ssid, sec, false, std::string(),
                                      app.now);
                    } else {
                        app.toast("Эта сеть уже подключена");
                    }
                    return true;
                }
                ry += kNetRowH;
            }
        }
        if (hit(x, y, 24, other_y(), 432, 48)) {
            off_armed = false;
            forget_armed = -1;
            ssid_field.clear();
            clear_secret();
            active_field = 1;
            mode = Mode::Hidden;
            scroll_y = 0;
            return true;
        }
        off_armed = false;
        forget_armed = -1;
        return false;
    }

    bool drag(int, int, int, int) override { return false; }

    bool key(int ksym, bool down) override {
        unsigned long k = (unsigned long)(unsigned)ksym;
        if (k == XK_Shift_L || k == XK_Shift_R) {
            shift_held = down;
            return false;
        }
        if (!down) return false;

        if (mode == Mode::Password || mode == Mode::Hidden) {
            if (k == XK_Escape || k == XF86XK_Back) {
                close_modal();
                return true;
            }
            if (k == XK_Return || k == XK_KP_Enter) {
                submit_current(app.now);
                return true;
            }
            TextField &f = (mode == Mode::Hidden && active_field == 1)
                               ? ssid_field
                               : pass_field;
            if (k == XK_BackSpace) { f.backspace(); return true; }
            if (k == XK_Delete) { f.erase_forward(); return true; }
            if (k == XK_Left) { f.left(); return true; }
            if (k == XK_Right) { f.right(); return true; }
            if (k == XK_Home) { f.home(); return true; }
            if (k == XK_End) { f.end(); return true; }
            if (mode == Mode::Hidden && k == XK_Tab) {
                active_field = active_field == 1 ? 2 : 1;
                return true;
            }
            unsigned cp = shifted_cp(k, keysym_cp(k), shift_held);
            if (cp >= 0x20 && cp != 0x7F) f.insert(cp);
            return true;
        }
        if (mode == Mode::ConfirmOpen) {
            if (k == XK_Escape || k == XF86XK_Back) close_modal();
            else if (k == XK_Return || k == XK_KP_Enter) submit_current(app.now);
            return true;
        }
        if (mode == Mode::Progress) {
            if (k == XK_Escape || k == XF86XK_Back) {
                if (!demo_progress) conn.cancel(app.now);
            }
            return true;
        }
        if (mode == Mode::Result) {
            if (k == XK_Escape || k == XF86XK_Back || k == XK_Return ||
                k == XK_KP_Enter)
                close_modal();
            return true;
        }
        return false;
    }
};

} // namespace

ScreenView *make_set_wifi() { return new Wifi(); }
