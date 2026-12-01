// Shade — quick settings over the home screen. Only real controls: Wi-Fi is
// toggled through ip(8), sound through MPD, brightness through sysfs; the
// airplane tile blocks the WLAN/BT rfkill nodes and stops the Wi-Fi service,
// and the notification cards show the MPD track and the actual wlan0 link.
#include "graphite.h"
#include "mpd.h"
#include "notify.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <glob.h>
#include <signal.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <arpa/inet.h>

namespace {

const int TX0 = 24, TY = 74, TW = 80, TH = 84, TGAP = 8;
const int SLX = 24, SLW = 432;
const int VOL_Y = 168, BRI_Y = 216;       // slider label y (track at +26)
const int CARD_Y = 270, CARD_H = 64, CARD_GAP = 8;
const int NOTICE_Y = 306, NOTICE_H = 44, NOTICE_STEP = 48, NOTICE_MAX = 3;
const int TILES = 4;

bool hit(int x, int y, int rx, int ry, int rw, int rh) {
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

int tx(int i) { return TX0 + i * (TW + TGAP); }

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' '))
        s.pop_back();
    size_t p = 0;
    while (p < s.size() && s[p] == ' ') p++;
    return s.substr(p);
}

std::string now_date() {
    static const char *wd[] = {"Вс", "Пн", "Вт", "Ср", "Чт", "Пт", "Сб"};
    static const char *mo[] = {"янв", "фев", "мар", "апр", "мая", "июн",
                               "июл", "авг", "сен", "окт", "ноя", "дек"};
    time_t t = time(nullptr);
    struct tm tmv;
    localtime_r(&t, &tmv);
    char b[32];
    std::snprintf(b, sizeof(b), "%s, %d %s", wd[tmv.tm_wday], tmv.tm_mday,
                  mo[tmv.tm_mon]);
    return std::string(b);
}

// ---------------------------------------------------------------- settings

bool wifi_pref_on() {
    const std::string v = cfg.get("wifi", "1");
    if (v == "on") return true;       // legacy value written by old shade
    if (v == "off") return false;
    return cfg.geti("wifi", 1) != 0;
}

void save_key(const char *k, const char *v) {
    settings_save_key(k, v);
    cfg.set(k, v);                    // keep the in-process settings live
}

// ---------------------------------------------------------------- brightness

int read_brightness() {
    FILE *f = std::fopen("/sys/class/leds/lcd-backlight/brightness", "rb");
    if (!f) return -1;
    int v = -1;
    if (std::fscanf(f, "%d", &v) != 1) v = -1;
    std::fclose(f);
    if (v < 0) return -1;
    return v > 255 ? 255 : v;
}

void write_brightness(int v) {
    int fd = ::open("/sys/class/leds/lcd-backlight/brightness", O_WRONLY | O_TRUNC);
    if (fd < 0) return;
    std::string s = std::to_string(v) + "\n";
    ssize_t n = ::write(fd, s.data(), s.size());
    (void)n;
    ::close(fd);
}

// ---------------------------------------------------------------- network

std::string read_ssid() {
    std::string s = cfg.get("ssid");
    if (s.empty()) s = cfg.get("wifi_ssid");
    if (!s.empty()) return s;

    FILE *p = ::popen("iwgetid -r wlan0 2>/dev/null", "r");
    if (p) {
        char b[128] = {0};
        if (std::fgets(b, sizeof(b), p)) s = trim(b);
        ::pclose(p);
    }
    if (!s.empty()) return s;

    glob_t g{};
    std::string found;
    if (glob("/etc/wpa_supplicant*.conf", 0, nullptr, &g) == 0) {
        for (size_t gi = 0; gi < g.gl_pathc && found.empty(); ++gi) {
            FILE *f = std::fopen(g.gl_pathv[gi], "rb");
            if (!f) continue;
            char line[256];
            while (std::fgets(line, sizeof(line), f)) {
                char *q = std::strstr(line, "ssid=\"");
                if (!q) continue;
                q += 6;
                char *e = std::strchr(q, '"');
                if (e) *e = 0;
                found = q;
                break;
            }
            std::fclose(f);
        }
        globfree(&g);
    }
    return found;
}

std::string read_ip() {
    std::string ip;
    struct ifaddrs *ifs = nullptr;
    if (getifaddrs(&ifs) != 0) return ip;
    for (struct ifaddrs *a = ifs; a; a = a->ifa_next) {
        if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET) continue;
        if (std::strcmp(a->ifa_name, "wlan0")) continue;
        char b[INET_ADDRSTRLEN] = {0};
        struct sockaddr_in *sin = (struct sockaddr_in *)a->ifa_addr;
        if (inet_ntop(AF_INET, &sin->sin_addr, b, sizeof(b))) ip = b;
    }
    freeifaddrs(ifs);
    return ip;
}

struct NetInfo {
    bool iface = false;      // the wlan0 device node exists
    bool up = false;         // operstate says up, or the interface holds an address
    std::string ssid, ip;
};

const char *net_root() {
    const char *e = std::getenv("GRAPHITE_NET_DIR");   // host preview/tests
    return (e && *e) ? e : "/sys/class/net";
}

std::string read_operstate() {
    FILE *f = std::fopen((std::string(net_root()) + "/wlan0/operstate").c_str(), "rb");
    if (!f) return std::string();
    char b[32] = {0};
    std::string s;
    if (std::fgets(b, sizeof(b), f)) s = trim(b);
    std::fclose(f);
    return s;
}

NetInfo read_net() {
    NetInfo n;
    n.iface = access((std::string(net_root()) + "/wlan0").c_str(), F_OK) == 0;
    n.ssid = read_ssid();
    n.ip = read_ip();
    // "unknown" is what several drivers report for an up interface without
    // carrier detection; an address is the stronger fact.
    n.up = n.iface && (read_operstate() == "up" || !n.ip.empty());
    return n;
}

// ---------------------------------------------------------------- rfkill

const char *rfkill_root() {
    const char *e = std::getenv("GRAPHITE_RFKILL_DIR");   // host preview/tests
    return (e && *e) ? e : "/sys/class/rfkill";
}

std::string read_line(const std::string &path) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return std::string();
    char b[128] = {0};
    std::string s;
    if (std::fgets(b, sizeof(b), f)) s = trim(b);
    std::fclose(f);
    return s;
}

bool iface_present() { return access((std::string(net_root()) + "/wlan0").c_str(), F_OK) == 0; }

bool iface_is_up() {
    std::string f = read_line(std::string(net_root()) + "/wlan0/flags");
    if (f.empty()) return false;
    return ((unsigned)std::strtoul(f.c_str(), nullptr, 0) & 1u) != 0;
}

// Airplane mode owns two radios: the Wi-Fi phy (cfg80211 rfkill "phy0") and
// the Bluetooth power node ("bt_power"). Both are read from sysfs, so the
// tile shows what the kernel allows, not what the settings file hopes for.
struct Rfkill {
    bool wifi_node = false;
    bool wifi_soft = false;
    int wifi_idx = -1;
    bool bt_node = false;
    bool bt_soft = false;
    int bt_idx = -1;
};

Rfkill read_rfkill() {
    Rfkill r;
    const std::string root = rfkill_root();
    DIR *d = ::opendir(root.c_str());
    if (!d) return r;
    while (struct dirent *e = ::readdir(d)) {
        if (std::strncmp(e->d_name, "rfkill", 6) != 0 || e->d_name[6] == '\0')
            continue;
        int idx = std::atoi(e->d_name + 6);
        if (idx < 0) continue;
        const std::string base = root + "/" + e->d_name;
        const std::string type = read_line(base + "/type");
        const std::string name = read_line(base + "/name");
        bool soft = read_line(base + "/soft") == "1";
        if (!r.wifi_node && (type == "wlan" || name.rfind("phy", 0) == 0)) {
            r.wifi_node = true;
            r.wifi_soft = soft;
            r.wifi_idx = idx;
        } else if (!r.bt_node && (name == "bt_power" || type == "bluetooth")) {
            r.bt_node = true;
            r.bt_soft = soft;
            r.bt_idx = idx;
        }
    }
    ::closedir(d);
    return r;
}

bool rfkill_write(int idx, bool block) {
    if (idx < 0) return false;
    const std::string p = std::string(rfkill_root()) + "/rfkill" +
                          std::to_string(idx) + "/soft";
    int fd = ::open(p.c_str(), O_WRONLY);
    if (fd < 0) return false;
    const char c = block ? '1' : '0';
    ssize_t n = ::write(fd, &c, 1);
    ::close(fd);
    return n == 1;
}

// rfkill(8) matches device indices and type keywords, not the "phy0" name on
// every version, so the numeric index is used when a direct write fails.
void rfkill_cli(int idx, bool block) {
    if (idx < 0) return;
    std::string cmd = std::string("rfkill ") + (block ? "block " : "unblock ") +
                      std::to_string(idx) + " 2>/dev/null";
    int rc = std::system(cmd.c_str());
    (void)rc;
}

std::string wifi_service_cmd(const char *action) {
    if (access("/etc/init.d/wifi", F_OK) != 0) return std::string();
    const char *rc = access("/sbin/rc-service", X_OK) == 0 ? "/sbin/rc-service"
                                                          : "rc-service";
    return std::string("exec ") + rc + " wifi " + action;
}

// ---------------------------------------------------------------- screen

struct Shade : ScreenView {
    bool wifi = true;
    int vol = -1;                 // 0..100, -1 = unknown
    int prev_vol = 60;
    int bright = -1;              // 0..255, -1 = unknown
    unsigned vol_set_at = 0;
    unsigned bright_at = 0;
    unsigned bright_written = 0;
    bool bright_pending = false;
    unsigned net_at = 0;
    int drag_dy = 0;
    NetInfo net;
    MpdClient *mpd = nullptr;
    Rfkill rf;
    bool air = false;             // Wi-Fi rfkill soft blocked (reality)
    unsigned air_at = 0;
    bool air_armed = false;       // "ещё тап" confirmation for turning it on
    pid_t act_pid = -1;           // rc-service wifi stop/start in flight
    int act_kind = 0;             // 1 = airplane on, 2 = airplane off
    unsigned act_at = 0;

    bool transient() const override { return true; }

    Shade() {
        wifi = wifi_pref_on();
        mpd = &mpd_client();
        mpd->set_queue_watch(false);
        prev_vol = 60;
        // Host-only visual fixture; absent from normal/device launches.
        if (const char *demo = std::getenv("GRAPHITE_SHADE_DEMO")) {
            char *end = nullptr;
            long requested = std::strtol(demo, &end, 10);
            int amount = end != demo && *end == '\0'
                ? static_cast<int>(std::max(0L, std::min(32L, requested))) : 0;
            for (int i = 0; i < amount; ++i) {
                char key[16], title[64], body[96];
                std::snprintf(key, sizeof(key), "demo-%d", i + 1);
                std::snprintf(title, sizeof(title), "Демо уведомление %d", i + 1);
                std::snprintf(body, sizeof(body), "Проверка карточки списка №%d", i + 1);
                NotifySpec spec{"shade-demo", key, title, body, 0, N_NORMAL, false};
                notify_push(spec);
            }
            if (std::getenv("GRAPHITE_SHADE_DEMO_DND") &&
                std::strcmp(std::getenv("GRAPHITE_SHADE_DEMO_DND"), "1") == 0)
                notify_set_dnd(true);
        }
    }

    const char *id() const override { return "shade"; }
    bool overlay() const override { return true; }
    bool animated() const override { return true; }

    void on_show() override {
        wifi = wifi_pref_on();
        net = read_net();
        net_at = app.now ? app.now : 1;
        refresh_air(app.now);
        air_armed = false;
        int v = mpd->status().volume;
        if (v >= 0) vol = v;
        bright = read_brightness();
        if (bright < 0) {
            int stored = cfg.geti("brightness", 150);
            bright = stored < 0 ? 0 : (stored > 255 ? 255 : stored);
        }
        bright_pending = false;
        drag_dy = 0;
        notify_mark_all_read();
    }

    void tick(unsigned now) override {
        mpd->tick(now);

        if (!mpd->connected()) vol = -1;
        if (mpd->connected() &&
            (vol_set_at == 0 || now - vol_set_at > 1500)) {
            int v = mpd->status().volume;
            if (v >= 0) vol = v;
        }

        if (net_at == 0 || now - net_at >= 10000) {
            net = read_net();
            net_at = now ? now : 1;
        }

        if (air_at == 0 || now - air_at >= 2000) refresh_air(now);
        poll_action(now);

        if (bright_pending && now - bright_at >= 400) {
            write_brightness(bright);
            save_key("brightness", std::to_string(bright).c_str());
            bright_pending = false;
        }
    }

    int bright_pct() const {
        if (bright < 0) return 0;
        return (bright * 100 + 127) / 255;
    }

    bool has_track() const { return mpd->connected() && mpd->has_song(); }
    bool has_wifi_card() const {
        // Without the device node there is no link to describe, even when a
        // saved SSID is still readable from the config files.
        return wifi && !air && net.iface && (!net.ssid.empty() || !net.ip.empty());
    }

    int shown_notifications(int count) const {
        return std::min(count, NOTICE_MAX);
    }

    int panel_h() const {
        int shown = shown_notifications(notify_list(nullptr));
        int rows = std::max(1, shown);
        return NOTICE_Y + rows * NOTICE_STEP + 30;
    }

    // ------------------------------------------------------------ actions

    void refresh_air(unsigned now) {
        rf = read_rfkill();
        air = rf.wifi_node && rf.wifi_soft;
        air_at = now ? now : 1;
    }

    // A persisted airplane mode wins over a stray `rfkill unblock all` (the
    // OpenRC rfkill service runs before wifi in boot, but an unblock after it
    // must not silently cancel the mode). Called when the shade opens only,
    // so a deliberate manual unblock is not fought while the panel is open.
    void enforce_airplane() {
        if (cfg.get("airplane", "0") != "1") return;
        if (!rf.wifi_node || rf.wifi_soft) return;
        if (!rfkill_write(rf.wifi_idx, true)) rfkill_cli(rf.wifi_idx, true);
        if (rf.bt_node && !rf.bt_soft)
            if (!rfkill_write(rf.bt_idx, true)) rfkill_cli(rf.bt_idx, true);
        if (iface_present()) {
            int rc = std::system("ip link set wlan0 down 2>/dev/null");
            (void)rc;
        }
        refresh_air(app.now);
    }

    bool radio_apply(bool block) {
        bool any = false;
        if (rf.wifi_node) {
            any = true;
            if (!rfkill_write(rf.wifi_idx, block)) rfkill_cli(rf.wifi_idx, block);
        }
        if (rf.bt_node) {
            any = true;
            if (!rfkill_write(rf.bt_idx, block)) rfkill_cli(rf.bt_idx, block);
        }
        return any;
    }

    bool spawn_action(const std::string &cmd, int kind, unsigned now) {
        pid_t p = fork();
        if (p == 0) {
            execl("/bin/sh", "sh", "-c", cmd.c_str(), (char *)nullptr);
            _exit(127);
        }
        if (p < 0) return false;
        act_pid = p;
        act_kind = kind;
        act_at = now ? now : 1;
        return true;
    }

    void finish_airplane(int kind, bool ok) {
        refresh_air(app.now);
        save_key("airplane", air ? "1" : "0");
        if (kind == 1) {
            if (air)
                app.toast("Режим полёта включён · Wi-Fi и BT выключены");
            else
                app.toast("Режим полёта: не удалось заблокировать радио");
        } else {
            if (air)
                app.toast("Режим полёта: радио осталось заблокировано");
            else if (!ok)
                app.toast("Режим полёта выключен · Wi-Fi не запустился");
            else if (iface_is_up())
                app.toast("Режим полёта выключен · Wi-Fi включён");
            else
                app.toast("Режим полёта выключен · Wi-Fi поднимается");
        }
        net_at = 0;
        app.invalidate();
    }

    void poll_action(unsigned now) {
        if (act_pid <= 0) return;
        int st = 0;
        pid_t r = waitpid(act_pid, &st, WNOHANG);
        bool done = false, ok = false;
        if (r == act_pid) {
            done = true;
            ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
        } else if (r < 0) {
            done = true;                  // already reaped elsewhere
        } else if (now > act_at && now - act_at >= 50000) {
            kill(act_pid, SIGKILL);
            waitpid(act_pid, &st, 0);
            done = true;
        }
        if (!done) return;
        int kind = act_kind;
        act_pid = -1;
        act_kind = 0;
        finish_airplane(kind, ok);
    }

    void airplane_on() {
        // Settings first: /etc/init.d/wifi and the supervisor read them, and a
        // reboot must come back in airplane mode.
        save_key("airplane", "1");
        save_key("wifi", "0");
        wifi = false;
        radio_apply(true);
        if (iface_present()) {
            int rc = std::system("ip link set wlan0 down 2>/dev/null");
            (void)rc;
        }
        refresh_air(app.now);
        const std::string cmd = wifi_service_cmd("stop");
        if (cmd.empty()) { finish_airplane(1, true); return; }
        if (!spawn_action(cmd, 1, app.now)) finish_airplane(1, false);
    }

    void airplane_off() {
        save_key("airplane", "0");
        save_key("wifi", "1");
        wifi = true;
        radio_apply(false);
        refresh_air(app.now);
        const std::string cmd = wifi_service_cmd("start");
        if (cmd.empty()) {
            if (iface_present()) {
                int rc = std::system("ip link set wlan0 up 2>/dev/null");
                (void)rc;
            }
            finish_airplane(2, true);
            return;
        }
        if (!spawn_action(cmd, 2, app.now)) finish_airplane(2, false);
    }

    void toggle_airplane() {
        if (act_pid > 0) {
            app.toast("Режим полёта: операция уже идёт");
            return;
        }
        refresh_air(app.now);
        if (!rf.wifi_node) {
            app.toast("Режим полёта: узел rfkill для Wi-Fi не найден");
            return;
        }
        if (!air) {
            if (!air_armed) {
                air_armed = true;
                app.toast("Ещё тап — режим полёта (Wi-Fi отключится)");
                return;
            }
            air_armed = false;
            airplane_on();
        } else {
            air_armed = false;
            airplane_off();
        }
    }

    void toggle_wifi() {
        if (air) {
            app.toast("Режим полёта включён · сначала выключите его");
            return;
        }
        bool want = !wifi;
        if (!iface_present()) {
            app.toast("Wi-Fi: адаптер wlan0 не найден");
            return;
        }
        int rc = std::system(want ? "ip link set wlan0 up 2>/dev/null"
                                  : "ip link set wlan0 down 2>/dev/null");
        if (rc != 0) {
            app.toast(want ? "Wi-Fi: не удалось включить"
                           : "Wi-Fi: не удалось выключить");
            return;                       // keep the old state
        }
        wifi = want;
        save_key("wifi", want ? "1" : "0");
        net_at = 0;                       // refresh the card on the next tick
    }

    void toggle_sound() {
        if (!mpd->connected()) {
            app.toast("MPD недоступен");
            return;
        }
        if (vol != 0) {
            if (vol > 0) prev_vol = vol;
            vol = 0;
        } else {
            vol = prev_vol > 0 ? prev_vol : 60;
        }
        vol_set_at = app.now;
        mpd->setvol(vol);
    }

    void set_volume(int x) {
        if (!mpd->connected()) {
            app.toast("MPD недоступен");
            return;
        }
        int pct = (x - SLX) * 100 / SLW;
        pct = std::max(0, std::min(100, pct));
        if (pct == vol) return;
        vol = pct;
        vol_set_at = app.now;
        if (pct > 0) prev_vol = pct;
        mpd->setvol(pct);
    }

    void set_brightness(int x) {
        int pct = (x - SLX) * 100 / SLW;
        pct = std::max(0, std::min(100, pct));
        int v = (pct * 255 + 50) / 100;
        v = std::max(0, std::min(255, v));
        if (v == bright) return;
        bright = v;
        bright_at = app.now;
        bright_pending = true;
        if (app.now - bright_written >= 80) {
            write_brightness(bright);
            bright_written = app.now;
        }
    }

    // ------------------------------------------------------------ drawing

    // Quick tile. `on` is the fact that fills the tile, `usable` false means
    // the hardware is absent (dim frame, no action pretence), `intent` paints
    // the icon in the accent colour when the saved setting is on but the link
    // is not, and `sub` carries the state in words.
    void draw_tile(Gfx &g, int i, const char *icn, const char *label, bool on,
                   bool usable = true, const char *sub = nullptr,
                   bool intent = false) {
        int x = tx(i);
        g.rect(x, TY, TW, TH, on ? theme.accent : theme.surf);
        if (!usable) g.frame(x, TY, TW, TH, theme.line2);
        uint16_t ic = !usable ? theme.line2
                    : on ? theme.onacc : intent ? theme.accent : theme.fg;
        icon(g, icn, x + TW / 2 - 13, TY + 16, 26, ic);
        // A tile with a state caption lifts its name to make room for it.
        g.text(x + TW / 2, TY + (sub && *sub ? 46 : 58), label, 11,
               !usable ? theme.dim : on ? theme.onacc : theme.dim, TF_CENTER);
        if (sub && *sub)
            g.text(x + TW / 2, TY + 64, g.fit(sub, 11, TW - 6), 11,
                   on ? theme.onacc : theme.dim, TF_CENTER);
    }

    void draw_card(Gfx &g, int y, const std::string &title,
                   const std::string &sub, const std::string &right) {
        g.rect(SLX, y, SLW, CARD_H, theme.surf);
        g.rect(SLX, y, 3, CARD_H, theme.accent);
        g.text(SLX + 16, y + 8, g.fit(title, 16, 300), 16, theme.fg, TF_BOLD);
        if (!right.empty())
            g.text(SLX + SLW, y + 11, g.fit(right, 11, 120), 11, theme.dim, TF_RIGHT);
        if (!sub.empty())
            g.text(SLX + 16, y + 34, g.fit(sub, 12, 380), 12, theme.dim);
    }

    // Same geometry as ui_slider, but the knob stays inside the track at 0 %
    // (the kit one starts 8 px to the left at the minimum).
    void draw_slider(Gfx &g, int y, int pct, const char *label,
                     const char *value) {
        pct = std::max(0, std::min(100, pct));
        g.text(SLX, y, label, 12, theme.dim);
        g.text(SLX + SLW, y, value, 12, theme.dim, TF_RIGHT);
        int ty = y + 30;
        g.rect(SLX, ty, SLW, 4, theme.track);
        int fw = SLW * pct / 100;
        if (fw > 0) g.rect(SLX, ty, fw, 4, theme.accent);
        int kx = SLX + fw - 8;
        kx = std::max(SLX, std::min(SLX + SLW - 16, kx));
        g.rect(kx, ty - 6, 16, 16, theme.accent);
    }

    void draw(Gfx &g) override {
        const int panel_height = panel_h();
        // the home screen below is drawn by App because overlay() is true
        for (int y = 0; y < 800; y++)
            for (int x = 0; x < 480; x++)
                g.cv.blend(x, y, 0, 150);

        g.rect(0, 0, 480, panel_height, theme.bg);
        for (int y = 12; y < panel_height; y += 24)
            for (int x = 0; x < 480; x++)
                g.cv.blend(x, y, theme.surf2, 20);

        // header: date and the settings icon
        g.text(240, 42, now_date(), 12, theme.dim, TF_CENTER);
        icon(g, "sliders", 434, 39, 22, theme.dim);

        // Quick tiles: Wi-Fi, sound (MPD mute), player, power, airplane mode.
        // The Wi-Fi tile separates the saved choice from the hardware: the
        // fill needs a live link, the icon shows intent, the caption the state.
        const bool wifi_up = net.iface && net.up && !air;
        const char *wifi_sub = air ? "полёт"
                             : !net.iface ? "нет wlan0"
                             : !wifi ? "выкл."
                             : wifi_up ? "в сети" : "нет сети";
        draw_tile(g, 0, "wifi", "Wi-Fi", wifi_up, net.iface, wifi_sub,
                  wifi && !air && !wifi_up);
        draw_tile(g, 1, "volume", "Звук", mpd->connected() && vol > 0);
        draw_tile(g, 2, "music", "Плеер", false);
        draw_tile(g, 3, "power", "Питание", false);

        // sliders
        if (vol >= 0) {
            std::string v = std::to_string(vol) + "%";
            draw_slider(g, VOL_Y, vol, "ГРОМКОСТЬ", v.c_str());
        } else {
            // MPD is not reachable: an empty track, no knob, no fake value
            g.text(SLX, VOL_Y, "ГРОМКОСТЬ", 12, theme.dim);
            g.text(SLX + SLW, VOL_Y, "MPD недоступен", 12, theme.dim, TF_RIGHT);
            g.rect(SLX, VOL_Y + 30, SLW, 4, theme.track);
        }

        if (bright >= 0) {
            int pct = bright_pct();
            std::string v = std::to_string(pct) + "%";
            draw_slider(g, BRI_Y, pct, "ЯРКОСТЬ", v.c_str());
        } else {
            draw_slider(g, BRI_Y, 0, "ЯРКОСТЬ", "—");
        }

        g.text(24, 272, "УВЕДОМЛЕНИЯ", 12, theme.fg, TF_BOLD);
        g.rect(220, 256, 112, 44, notify_dnd() ? theme.accent : theme.surf);
        g.text(276, 272, notify_dnd() ? "DND ВКЛ" : "DND ВЫКЛ", 11,
               notify_dnd() ? theme.onacc : theme.fg, TF_CENTER | TF_BOLD);
        const NotifyItem *list = nullptr;
        int n = notify_list(&list);
        if (n > NOTICE_MAX)
            g.text(212, 272, "+" + std::to_string(n - NOTICE_MAX), 11, theme.dim, TF_RIGHT);
        g.rect(340, 256, 116, 44, n ? theme.surf : theme.bg);
        g.text(398, 272, "ОЧИСТИТЬ", 11, n ? theme.fg : theme.dim, TF_CENTER | TF_BOLD);
        const int shown = shown_notifications(n);
        for (int i = 0; i < shown; ++i) {
            const NotifyItem &it = list[i];
            int y = NOTICE_Y + i * NOTICE_STEP;
            g.rect(SLX, y, SLW, 44, theme.surf);
            if (it.ongoing || it.unread) g.rect(SLX, y, 3, 44,
                it.ongoing ? theme.dim : theme.accent);
            g.text(SLX + 16, y + 6, g.fit(it.title, 12, 390), 12, theme.fg, TF_BOLD);
            if (it.text[0]) g.text(SLX + 16, y + 25, g.fit(it.text, 11, 390), 11, theme.dim);
        }
        if (!shown) g.text(240, panel_height - 44, "Нет уведомлений", 12, theme.dim, TF_CENTER);
        // grab handle
        g.rect(180, panel_height - 18, 120, 4, theme.line);
    }

    // ------------------------------------------------------------ input

    bool tap(int x, int y) override {
        drag_dy = 0;

        if (y >= panel_h()) { app.back(); return true; }
        if (hit(x, y, 340, 256, 116, 44)) {
            int before = notify_list(nullptr);
            if (before > 0) {
                notify_clear();
                int after = notify_list(nullptr);
                if (after == before) app.toast("Активные уведомления остаются");
                app.invalidate();
            }
            return true;
        }
        if (hit(x, y, 220, 256, 112, 44)) { notify_set_dnd(!notify_dnd()); app.invalidate(); return true; }
        if (x >= SLX && x < SLX + SLW && y >= NOTICE_Y && y < NOTICE_Y + NOTICE_MAX * NOTICE_STEP) {
            const NotifyItem *list = nullptr;
            int n = notify_list(&list);
            int row = (y - NOTICE_Y) / NOTICE_STEP;
            int shown = shown_notifications(n);
            if (row < shown && y - (NOTICE_Y + row * NOTICE_STEP) < NOTICE_H) {
                if (!notify_dismiss(list[row].id))
                    app.toast("Текущее уведомление нельзя закрыть");
                app.invalidate();
                return true;
            }
        }
        if (hit(x, y, 428, 32, 44, 44)) { app.open("set-root"); return true; }

        for (int i = 0; i < TILES; i++) {
            if (!hit(x, y, tx(i), TY, TW, TH)) continue;
            switch (i) {
            case 0: toggle_wifi(); break;
            case 1: toggle_sound(); break;
            case 2: app.open("player"); break;
            case 3: app.open("power"); break;
            }
            return true;
        }

        if (hit(x, y, 0, VOL_Y - 10, 480, 50)) {
            set_volume(x);
            return true;
        }
        if (hit(x, y, 0, BRI_Y - 8, 480, 50)) {
            set_brightness(x);
            return true;
        }

        int card_y = CARD_Y;
        if (has_track()) {
            if (hit(x, y, SLX, card_y, SLW, CARD_H)) {
                app.open("player");
                return true;
            }
            card_y += CARD_H + CARD_GAP;
        }
        if (has_wifi_card() && hit(x, y, SLX, card_y, SLW, CARD_H)) {
            app.open("set-wifi");
            return true;
        }
        return false;
    }

    bool drag(int x, int y, int dx, int dy) override {
        bool horiz = std::abs(dx) >= std::abs(dy);

        if (horiz && y >= VOL_Y - 8 && y < VOL_Y + 40) {
            set_volume(x);
            return true;
        }
        if (horiz && y >= BRI_Y - 8 && y < BRI_Y + 40) {
            set_brightness(x);
            return true;
        }

        if (dy > 0) drag_dy = 0;
        else drag_dy += dy;
        if (drag_dy <= -80) {
            drag_dy = 0;
            app.back();
            return true;
        }
        return false;
    }
};

} // namespace

ScreenView *make_shade() { return new Shade(); }
