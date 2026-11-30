// S9 "Доступ" — real dropbear service/status, the user password and a real
// SD backup. SSH cannot be enabled while `user` still has the shipped default
// password (the /etc/graphite-default-password marker).
#include "graphite.h"
#include "input.h"
#include "lock_auth.h"
#include "password.h"
#include <X11/XF86keysym.h>
#include <X11/XKBlib.h>
#include <X11/keysym.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <utmp.h>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <unistd.h>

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

std::string first_line(const std::string &s) {
    size_t e = s.find('\n');
    return trim(e == std::string::npos ? s : s.substr(0, e));
}

// Password dialog text helpers. Same masking rules as set_wifi.cpp.
std::string masked_text(const std::string &s) {
    size_t chars = 0;
    for (unsigned char c : s)
        if ((c & 0xC0) != 0x80) chars++;
    if (chars > 40) chars = 40;
    std::string out;
    for (size_t i = 0; i < chars; i++) out += "•";
    return out;
}

// Physical X keyboard -> UTF-8, same rules as set_wifi.cpp (ASCII, Latin-1,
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

// TextField keeps its heap buffer after clear(); overwrite it first.
void wipe_field(TextField &f) {
    std::string zeros(f.text().size(), '\0');
    f.set_text(zeros);
    password::wipe(zeros);
    f.clear();
}

std::string run(const char *cmd, int *rc = nullptr) {
    FILE *p = popen(cmd, "r");
    if (!p) {
        if (rc) *rc = -1;
        return "";
    }
    std::string out;
    char buf[256];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), p)) > 0) out.append(buf, n);
    int st = pclose(p);
    if (rc) *rc = st;
    return trim(out);
}

std::string dropbear_status() {
    std::string pid = run("pidof dropbear 2>/dev/null");
    if (!pid.empty()) {
        size_t sp = pid.find(' ');
        if (sp != std::string::npos) pid = pid.substr(0, sp);
        return "работает · pid " + pid;
    }
    std::string o = run("rc-service dropbear status 2>&1");
    if (o.find("does not exist") != std::string::npos ||
        o.find("not found") != std::string::npos)
        return "сервис не найден";
    if (o.find("crashed") != std::string::npos) return "сбой";
    if (o.find("started") != std::string::npos) return "работает";
    return "остановлен";
}

std::string iface_ip(const char *name) {
    struct ifaddrs *ifa = nullptr;
    if (getifaddrs(&ifa) != 0) return "";
    std::string out;
    for (struct ifaddrs *p = ifa; p; p = p->ifa_next) {
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET) continue;
        if (std::strcmp(p->ifa_name, name) != 0) continue;
        char buf[INET_ADDRSTRLEN] = {0};
        struct sockaddr_in *sin = (struct sockaddr_in *)p->ifa_addr;
        if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) out = buf;
    }
    freeifaddrs(ifa);
    return out;
}

std::string sessions_text() {
    setutent();
    int n = 0;
    std::string who;
    struct utmp *u;
    while ((u = getutent()) != nullptr) {
        if (u->ut_type != USER_PROCESS) continue;
        n++;
        if (who.empty()) who = u->ut_user;
    }
    endutent();
    if (!n) return "нет";
    return std::to_string(n) + " · " + who;
}

bool file_ok(const char *p) { return access(p, R_OK) == 0; }

bool copy_file(const char *src, const char *dst) {
    FILE *in = std::fopen(src, "rb");
    if (!in) return false;
    FILE *out = std::fopen(dst, "wb");
    if (!out) { std::fclose(in); return false; }
    char buf[4096];
    size_t n;
    bool ok = true;
    while ((n = std::fread(buf, 1, sizeof(buf), in)) > 0) {
        if (std::fwrite(buf, 1, n, out) != n) { ok = false; break; }
    }
    std::fflush(out);
    std::fclose(out);
    std::fclose(in);
    return ok;
}

std::string last_backup() {
    DIR *d = opendir("/media/sd");
    if (!d) return "нет";
    std::string best;
    struct dirent *e;
    while ((e = readdir(d)) != nullptr) {
        std::string nm = e->d_name;
        if (nm.compare(0, 7, "backup-") != 0) continue;
        if (nm > best) best = nm;
    }
    closedir(d);
    return best.empty() ? "нет" : best;
}

int kv(Gfx &g, int y, const char *key, const std::string &val, bool muted = false) {
    g.hline(0, y, g.cv.w, theme.line2);
    g.text(24, y + 8, g.fit(key, 12, 150), 12, theme.dim);
    g.text(184, y + 5, g.fit(val, 16, 272), 16, muted ? theme.dim : theme.fg);
    return y + 56;
}

int row(Gfx &g, int y, const char *name, const char *sub, const char *value,
        bool chev, bool disabled) {
    g.hline(0, y, g.cv.w, theme.line2);
    g.text(24, y + 7, g.fit(name, 16, 300), 16, disabled ? theme.dim : theme.fg);
    if (sub && *sub) g.text(24, y + 29, g.fit(sub, 12, 330), 12, theme.dim);
    if (value && *value)
        g.text(428, y + 19, g.fit(value, 12, 170), 12, theme.dim, TF_RIGHT);
    if (chev) icon(g, "chevron", 438, y + 20, 16, theme.dim);
    return y + 56;
}

int switch_row(Gfx &g, int y, const char *name, const char *sub, bool on) {
    g.hline(0, y, g.cv.w, theme.line2);
    g.text(24, y + 7, g.fit(name, 16, 360), 16, theme.fg);
    g.text(24, y + 29, g.fit(sub, 12, 360), 12, theme.dim);
    ui_switch(g, 412, y + 16, on);
    return y + 56;
}

void button(Gfx &g, int x, int y, int w, int h, const char *label, bool accent) {
    g.rect(x, y, w, h, accent ? theme.accent : theme.surf2);
    if (!accent) g.frame(x, y, w, h, theme.line2);
    g.text(x + w / 2, y + 16, label, 13, accent ? theme.onacc : theme.fg,
           TF_CENTER);
}

struct SetAccess : ScreenView {
    std::string auth_pin, new_pin;
    int auth_step = 0; // 0 idle, 1 current PIN, 2 new PIN, 3 confirm new PIN, 4 disable confirm
    int pin_top = 0;   // PIN row y, set by draw() and reused by tap()
    std::string auth_message;
    bool running = false;
    bool stop_armed = false;
    std::string status = "остановлен";
    std::string usb_ip, wifi_ip;
    std::string sessions = "нет";
    std::string last = "нет";

    // Password change dialog, independent of the PIN dialog.
    bool pass_open = false;
    bool pass_changing = false;
    bool pass_pending_ssh = false;  // opened because SSH was being enabled
    int pass_field = 1;             // 1 = new, 2 = repeat
    bool show_new = false, show_repeat = false;
    bool shift_held = false;
    bool demo_dialog = false;       // host preview only
    bool demo_default = false;      // host preview only
    std::string pass_error;         // validation or chpasswd failure
    std::string pass_notice;        // why the dialog was opened
    int pass_top = 292;             // password row y, set by draw()
    TextField pass_new{256}, pass_repeat{256};
    KbModel keyboard;
    password::Changer changer;

    SetAccess() {
        refresh();
        setup_demo();
    }
    ~SetAccess() override {
        changer.reset();
        wipe_field(pass_new);
        wipe_field(pass_repeat);
    }

    void on_show() override { refresh(); }

    // ------------------------------------------------------- password state
    bool password_is_default() const {
        return demo_default || password::default_active();
    }

    void setup_demo() {
        const char *d = std::getenv("GRAPHITE_PASSWORD_DEMO");
        if (!d || !*d) return;
        demo_dialog = true;   // any demo state: never call chpasswd
        std::string v = d;
        if (v == "default") {
            demo_default = true;
            return;
        }
        if (v != "dialog" && v != "mismatch") return;
        open_password(false);
        pass_new.set_text("graphite2026");
        pass_repeat.set_text(v == "mismatch" ? "graphite2027" : "graphite2026");
        if (v == "mismatch")
            pass_error = password::error_text(password::Result::Mismatch);
    }

    void open_password(bool for_ssh) {
        auth_step = 0;
        auth_pin.clear();
        new_pin.clear();
        auth_message.clear();
        pass_open = true;
        pass_changing = false;
        pass_pending_ssh = for_ssh;
        pass_field = 1;
        show_new = show_repeat = false;
        pass_error.clear();
        pass_notice = for_ssh ? "Сначала смените пароль пользователя" : "";
        pass_new.clear();
        pass_repeat.clear();
        changer.reset();
    }

    void close_password() {
        pass_open = false;
        pass_changing = false;
        pass_pending_ssh = false;
        pass_field = 1;
        show_new = show_repeat = false;
        pass_error.clear();
        pass_notice.clear();
        wipe_field(pass_new);
        wipe_field(pass_repeat);
        changer.reset();
        app.invalidate();
    }

    void submit_password() {
        if (pass_changing || changer.running()) return;
        std::string a = pass_new.text();
        std::string b = pass_repeat.text();
        password::Result r = password::validate(a, b);
        if (r != password::Result::Ok) {
            pass_error = password::error_text(r);
            password::wipe(a);
            password::wipe(b);
            return;
        }
        if (demo_dialog) {
            // Host preview: never call chpasswd for a screenshot.
            password::wipe(a);
            password::wipe(b);
            pass_error = "демо-режим: chpasswd не вызывается";
            return;
        }
        bool started = changer.start("user", a, app.now ? app.now : 1);
        password::wipe(a);
        password::wipe(b);
        if (!started) {
            pass_error = "Не удалось запустить chpasswd";
            return;
        }
        pass_error.clear();
        pass_changing = true;
        wipe_field(pass_new);
        wipe_field(pass_repeat);
    }

    void refresh() {
        status = dropbear_status();
        running = status.find("работает") != std::string::npos;
        usb_ip = iface_ip("usb0");
        if (usb_ip.empty()) usb_ip = iface_ip("rndis0");
        wifi_ip = iface_ip("wlan0");
        sessions = sessions_text();
        last = last_backup();
    }

    void set_ssh(bool want) {
        const char *act = want ? "start" : "stop";
        int rc = 0;
        std::string out = run((std::string("rc-service dropbear ") + act +
                               " 2>&1").c_str(), &rc);
        if (rc != 0)
            out = run((std::string("sudo -n rc-service dropbear ") + act +
                       " 2>&1").c_str(), &rc);
        // rc-service changes this boot only; without the runlevel entry SSH
        // silently vanished after a reboot. Persist the user's choice.
        if (rc == 0) {
            std::string upd = std::string("rc-update ") + (want ? "add" : "del") +
                              " dropbear default 2>&1";
            int urc = 0;
            run(upd.c_str(), &urc);
            if (urc != 0)
                run((std::string("sudo -n ") + upd).c_str(), &urc);
        }
        refresh();
        if (running == want) {
            app.toast(want ? "dropbear запущен" : "dropbear остановлен");
            return;
        }
        std::string why = first_line(out);
        if (why.empty()) why = want ? "не запустился" : "не остановился";
        std::string t = "Не вышло: " + why;
        app.toast(t.c_str());
    }

    void backup() {
        struct statvfs v;
        if (statvfs("/media/sd", &v) != 0) {
            app.toast("SD не смонтирована");
            return;
        }
        char name[48];
        time_t t = time(nullptr);
        struct tm tmv;
        localtime_r(&t, &tmv);
        std::strftime(name, sizeof(name), "backup-%Y%m%d-%H%M", &tmv);
        std::string dir = std::string("/media/sd/") + name;
        if (::mkdir(dir.c_str(), 0755) != 0 && errno != EEXIST) {
            std::string e = std::string("Не удалось: ") + std::strerror(errno);
            app.toast(e.c_str());
            return;
        }
        bool any = false, ok = true;
        if (file_ok("/etc/lgtest-settings")) {
            ok = copy_file("/etc/lgtest-settings",
                           (dir + "/lgtest-settings").c_str()) && ok;
            any = true;
        }
        if (file_ok("/home/user/.config/graphite/pins")) {
            ok = copy_file("/home/user/.config/graphite/pins",
                           (dir + "/pins").c_str()) && ok;
            any = true;
        }
        if (!any) {
            app.toast("Нечего копировать: нет настроек");
            return;
        }
        if (!ok) {
            app.toast("Не удалось скопировать в /media/sd");
            return;
        }
        last = name;
        std::string msg = "Бэкап: " + dir;
        app.toast(msg.c_str());
    }

    const char *id() const override { return "set-access"; }

    void draw_auth(Gfx &g) {
        g.rect(12, 192, 456, 444, theme.surf);
        const char *title = auth_step == 1 ? "Введите текущий PIN" : auth_step == 2 ? "Новый PIN (4–8 цифр)" : auth_step == 3 ? "Повторите новый PIN" : auth_step == 4 ? "Управление PIN" : "Отключить PIN?";
        if(auth_step==4){g.text(240,290,"СМЕНИТЬ PIN",18,theme.fg,TF_CENTER);g.rect(48,274,384,64,theme.bg);g.text(240,294,"СМЕНИТЬ PIN",18,theme.fg,TF_CENTER);g.rect(48,358,384,64,theme.bg);g.text(240,378,"ОТКЛЮЧИТЬ PIN",18,theme.fg,TF_CENTER);g.text(240,646,"ОТМЕНА",12,theme.dim,TF_CENTER);return;}
        g.text(240, 212, title, 18, theme.fg, TF_CENTER);
        for (size_t i=0;i<auth_pin.size() && i<8;i++) g.rect(240-(int)(std::min<size_t>(auth_pin.size(),8)-1)*18/2+(int)i*18-4,256,8,8,theme.accent);
        const char *keys[]={"1","2","3","4","5","6","7","8","9","DEL","0","OK"};
        for(int i=0;i<12;i++){int x=42+(i%3)*132,y=290+(i/3)*72;g.rect(x,y,112,56,theme.bg);g.text(x+56,y+16,keys[i],18,theme.fg,TF_CENTER);}
        if(!auth_message.empty())g.text(240,590,g.fit(auth_message,12,420),12,theme.accent,TF_CENTER);
        g.text(240,646,"ОТМЕНА",12,theme.dim,TF_CENTER);
    }

    // ---------------------------------------------------- password dialog
    void draw_field(Gfx &g, int x, int y, int w, int h,
                    const std::string &value, bool masked, bool active) {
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

    void draw_eye(Gfx &g, int x, int y, bool shown) {
        icon(g, shown ? "shield" : "lock", x + 8, y + 16, 18, theme.dim);
        g.text(x + 32, y + 19, shown ? "СКРЫТЬ" : "ПОКАЗАТЬ", 11, theme.fg);
    }

    void draw_password(Gfx &g) {
        g.rect(20, 96, 440, 416, theme.bg);
        g.frame(20, 96, 440, 416, theme.line);
        g.text(40, 116, "Пароль пользователя", 20, theme.fg, TF_BOLD);
        std::string sub = pass_notice.empty()
                              ? "user · смена через chpasswd"
                              : pass_notice;
        g.text(40, 150, g.fit(sub, 12, 400), 12,
               pass_notice.empty() ? theme.dim : theme.accent);
        g.text(40, 176, "НОВЫЙ ПАРОЛЬ", 11, theme.dim);
        draw_field(g, 40, 196, 296, 52, pass_new.text(), !show_new,
                   pass_field == 1);
        draw_eye(g, 344, 196, show_new);
        g.text(40, 262, "ПОВТОР", 11, theme.dim);
        draw_field(g, 40, 280, 296, 52, pass_repeat.text(), !show_repeat,
                   pass_field == 2);
        draw_eye(g, 344, 280, show_repeat);
        g.text(40, 342, "8–63 символа · пробелы и юникод можно", 11,
               theme.dim);
        g.text(40, 360, "пароль не сохраняется и не пишется в лог", 11,
               theme.dim);
        if (pass_changing)
            g.text(40, 392, "Меняю пароль…", 12, theme.accent);
        else if (!pass_error.empty())
            g.text(40, 392, g.fit(pass_error, 12, 400), 12, theme.accent);
        button(g, 40, 436, 200, 48, "СОХРАНИТЬ", true);
        button(g, 256, 436, 184, 48, "ОТМЕНА", false);
        keyboard.draw(g);
    }

    void draw(Gfx &g) override {
        ui_bg(g);
        ui_header(g, "Доступ", "SSH · DROPBEAR", !pass_open);
        int y = 96;
        y = ui_section(g, y, "SSH");
        y = switch_row(g, y, "Dropbear целиком", "остановка рвёт SSH на всех интерфейсах", running);
        y = kv(g, y, "СТАТУС", status, !running);

        // IPs only: the row has 272 px, "USB 172.16.42.1 · Wi-Fi 192.168…"
        // was truncated. The section is already SSH, so the addresses suffice.
        std::string ips;
        if (!usb_ip.empty()) ips = usb_ip;
        if (!wifi_ip.empty()) ips += (ips.empty() ? "" : " · ") + wifi_ip;
        if (ips.empty()) ips = "—";
        y = kv(g, y, "СЕТЬ", ips);
        pass_top = y;
        y = ui_row(g, y, "Пароль пользователя", "user · тап — сменить",
                   password_is_default() ? "по умолчанию" : "изменён", true,
                   false);
        y = kv(g, y, "СЕССИИ И КЛЮЧИ",
               sessions + " · " +
                   (file_ok("/home/user/.ssh/authorized_keys") ? "ключ есть"
                                                               : "ключа нет"));

        y = ui_section(g, y, "СЕРВИС");
        y = row(g, y, "Бэкап настроек на SD", "lgtest-settings + pins · mkdir + cp",
                "", true, false);
        y = kv(g, y, "ПОСЛЕДНИЙ БЭКАП", last, last == "нет");

        y = ui_section(g, y, "НЕДОСТУПНО");
        y = kv(g, y, "ОТПЕЧАТОК И ЛИЦО", "нет датчика", true);
        y = kv(g, y, "ПОИСК УСТРОЙСТВА", "нет сервиса и SIM", true);

        g.text(24, y + 6, "start/stop — rc-service dropbear · sudo при отказе",
               11, theme.dim);

        g.text(24, 781, "ДОСТУП · SSH", 11, theme.dim);
        g.text(456, 781, running ? "dropbear" : "dropbear · стоп", 11, theme.dim,
               TF_RIGHT);
        // The PIN row follows the hint line; tap() uses the same stored y so a
        // change in the flow above can never leave a dead or shifted hit zone.
        pin_top = y + 26;
        g.hline(0, pin_top, g.cv.w, theme.line2);
        g.text(24, pin_top + 7, lock_auth::enabled() ? "PIN блокировки · включён" : "PIN блокировки · выключен", 14, theme.fg);
        g.text(24, pin_top + 29, lock_auth::enabled() ? "Тап: сменить или отключить" : "Тап: включить PIN", 12, theme.dim);
        if (pass_open) draw_password(g);
        else if (auth_step) draw_auth(g);
    }

    bool tap_password(int x, int y) {
        if (y >= 512) {
            if (pass_changing) return true;
            InputEvent e = keyboard.hit(x, y);
            TextField &f = pass_field == 1 ? pass_new : pass_repeat;
            switch (e.action) {
            case InputAction::Character: f.insert(e.codepoint); break;
            case InputAction::Space: f.insert(' '); break;
            case InputAction::Backspace: f.backspace(); break;
            case InputAction::DeleteForward: f.erase_forward(); break;
            case InputAction::Left: f.left(); break;
            case InputAction::Right: f.right(); break;
            case InputAction::Home: f.home(); break;
            case InputAction::End: f.end(); break;
            case InputAction::Enter: submit_password(); break;
            case InputAction::Cancel: close_password(); break;
            default: break;
            }
            return true;
        }
        if (hit(x, y, 344, 196, 112, 52)) {
            pass_field = 1;
            show_new = !show_new;
            return true;
        }
        if (hit(x, y, 40, 196, 300, 52)) {
            pass_field = 1;
            return true;
        }
        if (hit(x, y, 344, 280, 112, 52)) {
            pass_field = 2;
            show_repeat = !show_repeat;
            return true;
        }
        if (hit(x, y, 40, 280, 300, 52)) {
            pass_field = 2;
            return true;
        }
        if (pass_changing) return true;
        if (hit(x, y, 40, 436, 200, 48)) {
            submit_password();
            return true;
        }
        if (hit(x, y, 256, 436, 184, 48)) {
            close_password();
            return true;
        }
        return true;
    }

    bool tap(int x, int y) override {
        if (pass_open) return tap_password(x, y);
        if(auth_step) {
            if(y>=630 && y<680){auth_step=0;auth_pin.clear();new_pin.clear();auth_message.clear();return true;}
            if(auth_step==4){if(y>=274&&y<338){auth_step=2;auth_message.clear();return true;}if(y>=358&&y<422){auth_step=5;auth_pin.clear();auth_message.clear();return true;}return true;}
            if(auth_step==5){if(y>=290&&y<578){int c=(x-42)/132,r=(y-290)/72;if(x<42||c<0||c>2||r<0||r>3)return true;int idx=r*3+c;if(idx==9){if(!auth_pin.empty())auth_pin.pop_back();}else if(idx==11){auto result=lock_auth::clear(auth_pin);auth_message=result==lock_auth::Result::Ok?"PIN отключён":"Текущий PIN неверен или ошибка файла";auth_step=0;auth_pin.clear();app.toast(auth_message.c_str());}else if(auth_pin.size()<8)auth_pin.push_back(char('0'+(idx==10?0:idx+1)));}return true;}
            if(y>=290 && y<578){int c=(x-42)/132,r=(y-290)/72;if(x<42||c<0||c>2||r<0||r>3)return true;int idx=r*3+c;
                if(idx==9){if(!auth_pin.empty())auth_pin.pop_back();}
                else if(idx==11){
                    if(auth_step==1){if(lock_auth::verify(auth_pin)!=lock_auth::Result::Ok){auth_pin.clear();auth_message="Текущий PIN неверен";}else{auth_pin.clear();auth_step=lock_auth::enabled()?4:2;auth_message.clear();}}
                    else if(auth_step==2){if(!lock_auth::valid_pin(auth_pin)){auth_pin.clear();auth_message="Нужно 4–8 цифр";}else{new_pin=auth_pin;auth_pin.clear();auth_step=3;}}
                    else if(auth_step==3){if(auth_pin!=new_pin){auth_pin.clear();new_pin.clear();auth_step=2;auth_message="PIN не совпали · введите новый снова";}else{auto r=lock_auth::set(auth_pin);auth_message=r==lock_auth::Result::Ok?"PIN сохранён":"Ошибка записи PIN";auth_step=0;auth_pin.clear();new_pin.clear();app.toast(auth_message.c_str());}}
                } else if(auth_pin.size()<8)auth_pin.push_back(char('0'+(idx==10?0:idx+1)));
                return true;
            }
            return true;
        }
        if(hit(x,y,0,pin_top,480,56)){auth_step=lock_auth::enabled()?1:2;auth_pin.clear();new_pin.clear();auth_message.clear();return true;}
        if (hit(x, y, 0, pass_top, 480, 56)) {
            open_password(false);
            return true;
        }
        if (hit(x, y, 0, 124, 480, 56)) {
            if (running) {
                // Turning SSH off is never blocked by the password policy.
                if (!stop_armed) {
                    stop_armed = true;
                    app.toast("Внимание: отключит SSH везде. Повторный тап подтверждает");
                } else {
                    stop_armed = false;
                    set_ssh(false);
                }
                return true;
            }
            stop_armed = false;
            if (password_is_default()) {
                // Do not start the service with a known password; the dialog
                // itself carries the "change it first" notice.
                open_password(true);
                return true;
            }
            set_ssh(true);
            return true;
        }
        if (hit(x, y, 0, 432, 480, 56)) {
            backup();
            return true;
        }
        return false;
    }

    // chpasswd runs in a child; the app only ticks animated screens, once a
    // second. The dialog stays open with "Меняю пароль…" until then.
    void tick(unsigned now) override {
        if (!changer.running()) return;
        if (!changer.poll(now)) return;
        bool ok = changer.ok();
        bool timeout = changer.timed_out();
        int rc = changer.exit_code();
        changer.reset();
        pass_changing = false;
        if (ok) {
            bool pending_ssh = pass_pending_ssh;
            bool marker_gone = password::clear_marker();
            close_password();
            if (!marker_gone) {
                // The password is new, but the marker still claims otherwise.
                app.toast("Пароль изменён · отметка не снята");
                return;
            }
            if (pending_ssh) {
                set_ssh(true);
                if (running) app.toast("Пароль изменён · SSH включён");
            } else {
                app.toast("Пароль изменён");
            }
            return;
        }
        if (timeout) {
            pass_error = "Не удалось изменить пароль · таймаут 10 с";
        } else if (rc == 127) {
            pass_error = "Не удалось изменить пароль · нет /usr/bin/chpasswd";
        } else if (rc > 0) {
            pass_error = "Не удалось изменить пароль · код " +
                         std::to_string(rc);
        } else {
            pass_error = "Не удалось изменить пароль · прервано";
        }
    }

    bool animated() const override { return pass_open || changer.running(); }

    bool key(int ksym, bool down) override {
        unsigned long k = (unsigned long)(unsigned)ksym;
        if (k == XK_Shift_L || k == XK_Shift_R) {
            shift_held = down;
            return false;
        }
        if (!down || !pass_open) return false;
        if (k == XK_Escape || k == XF86XK_Back) {
            if (!pass_changing) close_password();
            return true;
        }
        if (pass_changing) return true;
        if (k == XK_Return || k == XK_KP_Enter) {
            submit_password();
            return true;
        }
        if (k == XK_Tab) {
            pass_field = pass_field == 1 ? 2 : 1;
            return true;
        }
        TextField &f = pass_field == 1 ? pass_new : pass_repeat;
        if (k == XK_BackSpace) { f.backspace(); return true; }
        if (k == XK_Delete) { f.erase_forward(); return true; }
        if (k == XK_Left) { f.left(); return true; }
        if (k == XK_Right) { f.right(); return true; }
        if (k == XK_Home) { f.home(); return true; }
        if (k == XK_End) { f.end(); return true; }
        unsigned cp = shifted_cp(k, keysym_cp(k), shift_held);
        if (cp >= 0x20 && cp != 0x7F) f.insert(cp);
        return true;
    }
};

} // namespace

ScreenView *make_set_access() { return new SetAccess(); }
