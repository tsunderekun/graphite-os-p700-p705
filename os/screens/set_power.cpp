// S1 "Питание" — battery/source facts, CPU state, lock and power off.
// The USB-economy switch and the frequency limit only wrote settings keys and
// changed nothing, so they are gone; the real sysfs values stay.
#include "graphite.h"
#include "battery.h"
#include "power_policy.h"
#include <X11/keysym.h>
#include <X11/XF86keysym.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cerrno>
#include <string>
#include <vector>
#include <fcntl.h>
#include <unistd.h>

namespace {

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

struct Pwr { BatteryInfo battery; std::string header = "НЕТ ДАННЫХ"; };

Pwr read_power() {
    Pwr p;
    p.battery = battery_read();
    const auto &b = p.battery;
    if (b.present) p.header = b.capacity >= 0 ? "АКБ · " + std::to_string(b.capacity) + "%" : "АКБ";
    else if (b.valid) p.header = "БЕЗ АКБ";
    if (b.usb_online || b.ac_online) p.header += " · ПИТАНИЕ ПОДКЛЮЧЕНО";
    return p;
}

std::string voltage_text(long long uv) {
    if (uv <= 0) return "";
    char b[32];
    std::snprintf(b, sizeof(b), "%.1f В", uv / 1000000.0);
    std::string s(b);
    for (char &c : s) if (c == '.') c = ',';
    return s;
}

std::string cpu_freq() {
    std::string s = rd("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq");
    if (s.empty()) s = rd("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_cur_freq");
    if (s.empty()) return "—";
    int khz = std::atoi(s.c_str());
    if (khz <= 0) return "—";
    return std::to_string(khz / 1000) + " МГц";
}

// Host preview can point this at a scratch tree; on the device it is the
// kernel's cpu0 cpufreq directory.
std::string cpufreq_dir() {
    const char *env = std::getenv("GRAPHITE_CPUFREQ_DIR");   // host preview only
    return env && *env ? std::string(env) : "/sys/devices/system/cpu";
}

std::string gov_node(int cpu) {
    return cpufreq_dir() + "/cpu" + std::to_string(cpu) + "/cpufreq/scaling_governor";
}

std::string cpu_gov() {
    std::string s = rd(gov_node(0));
    return s.empty() ? "—" : s;
}

// The kernel exports the list as one space-separated line.
std::vector<std::string> governor_list() {
    std::string s = rd(cpufreq_dir() + "/cpu0/cpufreq/scaling_available_governors");
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n')) i++;
        size_t j = i;
        while (j < s.size() && s[j] != ' ' && s[j] != '\t' && s[j] != '\n') j++;
        if (j > i) out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

bool write_value(const std::string &path, const std::string &value) {
    int fd = ::open(path.c_str(), O_WRONLY | O_TRUNC);
    if (fd < 0) return false;
    std::string s = value + "\n";
    ssize_t n = ::write(fd, s.data(), s.size());
    int saved = errno;
    int cr = ::close(fd);
    errno = saved;
    return n == (ssize_t)s.size() && cr == 0;
}

// cpufreq may expose one policy per CPU; write every node that exists and
// trust the cpu0 read-back as the result.
bool apply_governor(const std::string &name) {
    if (name.empty()) return false;
    bool any = false;
    for (int cpu = 0; cpu < 8; cpu++) {
        std::string path = gov_node(cpu);
        if (::access(path.c_str(), F_OK) != 0) continue;
        any = true;
        (void)write_value(path, name);
    }
    return any && rd(gov_node(0)) == name;
}

std::string load_text() {
    FILE *f = std::fopen("/proc/loadavg", "rb");
    if (!f) return "—";
    char b[128] = {0};
    if (!std::fgets(b, sizeof(b), f)) { std::fclose(f); return "—"; }
    std::fclose(f);
    float a = 0, b2 = 0, c = 0;
    if (std::sscanf(b, "%f %f %f", &a, &b2, &c) != 3) return "—";
    char out[64];
    std::snprintf(out, sizeof(out), "%.2f · %.2f · %.2f", a, b2, c);
    std::string s(out);
    for (char &ch : s) if (ch == '.') ch = ',';
    return s;
}

std::string mem_text() {
    FILE *f = std::fopen("/proc/meminfo", "rb");
    if (!f) return "—";
    long total = -1, avail = -1;
    char line[256];
    while (std::fgets(line, sizeof(line), f)) {
        long v = 0;
        if (std::sscanf(line, "MemTotal: %ld kB", &v) == 1) total = v;
        else if (std::sscanf(line, "MemAvailable: %ld kB", &v) == 1) avail = v;
        if (total >= 0 && avail >= 0) break;
    }
    std::fclose(f);
    if (total <= 0 || avail < 0) return "—";
    return std::to_string(avail / 1024) + " / " + std::to_string(total / 1024) + " МБ";
}

void section(Gfx &g, int y, const char *label) {
    ui_section(g, y, label);
}

void kv(Gfx &g, int y, const char *k, const std::string &v, bool muted, bool first,
        bool chevron = false) {
    if (!first) g.hline(0, y, g.cv.w, theme.line2);
    g.text(24, y + 8, g.fit(k, 12, 150), 12, theme.dim);
    g.text(184, y + 5, g.fit(v, 16, chevron ? 236 : 272), 16, muted ? theme.dim : theme.fg);
    if (chevron) icon(g, "chevron", 440, y + 20, 16, theme.dim);
}

void button(Gfx &g, int y, const char *label) {
    g.rect(24, y, 432, 48, theme.surf);
    g.text(240, y + 17, label, 13, theme.fg, TF_CENTER);
}

struct Power : ScreenView {
    unsigned last_refresh = 0;
    Pwr pwr;
    std::string freq = "—";
    std::string gov = "—";
    std::string load = "—";
    std::string mem = "—";
    std::vector<std::string> govs;
    bool picking = false;

    Power() { refresh(); }

    const char *id() const override { return "set-power"; }

    // The screen object is cached; never come back with the picker still open.
    void on_show() override { picking = false; }

    void refresh() {
        pwr = read_power();
        freq = cpu_freq();
        gov = cpu_gov();
        govs = governor_list();
        load = load_text();
        mem = mem_text();
    }

    // 3 columns so all 16 governors of this kernel fit without scrolling and
    // every cell stays well above the 44 px tap target.
    struct Cells { int cols, cw, rh, x0, y0, rows; };
    Cells cells() const {
        Cells c{3, 144, 56, 24, 152, 0};
        c.rows = (int)((govs.size() + (size_t)c.cols - 1) / (size_t)c.cols);
        int avail = 736 - c.y0;
        if (c.rows > 0 && c.rows * c.rh > avail) {
            c.rh = avail / c.rows;
            if (c.rh < 44) c.rh = 44;
        }
        return c;
    }

    void draw_picker(Gfx &g) {
        ui_bg(g);
        ui_header(g, "CPU · GOVERNOR", "ВЫБОР ИЗ ДОСТУПНЫХ", true);
        if (govs.empty()) {
            g.text(24, 120, "Список недоступен: нет scaling_available_governors",
                   13, theme.dim);
        } else {
            Cells c = cells();
            for (int i = 0; i < (int)govs.size(); i++) {
                int col = i % c.cols, row = i / c.cols;
                int x = c.x0 + col * c.cw, y = c.y0 + row * c.rh;
                bool on = govs[i] == gov;
                g.rect(x + 2, y + 2, c.cw - 8, c.rh - 6, on ? theme.surf2 : theme.surf);
                if (on) g.frame(x + 2, y + 2, c.cw - 8, c.rh - 6, theme.accent);
                g.text(x + 12, y + (c.rh - 13) / 2,
                       g.fit(govs[i], 13, c.cw - 44), 13,
                       on ? theme.accent : theme.fg);
                if (on) icon(g, "check", x + c.cw - 26, y + (c.rh - 16) / 2, 16, theme.accent);
            }
        }
        g.text(24, 700, "Тап применяет сразу и сохраняет выбор", 11, theme.dim);
        g.text(24, 781, "CPU · частотная политика ядра", 11, theme.dim);
        g.text(456, 781, "назад — отмена", 11, theme.dim, TF_RIGHT);
    }

    void choose(const std::string &name) {
        picking = false;
        if (name == gov) { app.toast(("CPU · " + name).c_str()); return; }
        bool ok = apply_governor(name);
        refresh();
        if (!ok || gov != name) {
            app.toast(("Не удалось · осталось " + gov).c_str());
            return;
        }
        if (!settings_save_key("governor", name.c_str()))
            app.toast("CPU применён · настройка не сохранена");
        else
            app.toast(("CPU · " + name).c_str());
        app.invalidate();
    }

    void tick(unsigned now) override {
        if (last_refresh == 0) { last_refresh = now; refresh(); return; }
        if (now - last_refresh >= 3000) { last_refresh = now; refresh(); }
    }

    bool animated() const override { return true; }

    void draw(Gfx &g) override {
        ui_bg(g);
        ui_header(g, "Питание", pwr.header.c_str(), true);

        section(g, 96, "СОСТОЯНИЕ");
        const auto &b = pwr.battery;
        std::string batt = b.present ? (b.capacity >= 0 ? std::to_string(b.capacity) + "%" : "есть") :
                           (b.valid ? "нет" : "нет данных");
        std::string volts = b.present ? voltage_text(b.voltage_uv) : "";
        if (!volts.empty()) batt += " · " + volts;
        kv(g, 124, "БАТАРЕЯ", batt, !b.valid, true);
        const char *state = !b.valid ? "Неизвестно" : b.status == "Charging" ? "Заряжается" :
            b.status == "Full" ? "Полная" : b.status == "Discharging" ? "Разряжается" : "Неизвестно";
        kv(g, 180, "СОСТОЯНИЕ", state, !b.valid || std::string(state) == "Неизвестно", false);
        const char *source = b.usb_online ? "USB" : b.ac_online ? "Адаптер" : "Нет";
        kv(g, 236, "ИСТОЧНИК", source, !b.usb_online && !b.ac_online, false);
        kv(g, 292, "ТОК И МОЩНОСТЬ", "измерение недоступно", true, false);

        section(g, 348, "СИСТЕМА");
        kv(g, 376, "ЧАСТОТА", freq, freq == "—", true);
        kv(g, 432, "CPU", gov, gov == "—", false, gov != "—");
        kv(g, 488, "ЗАГРУЗКА", load, load == "—", false);
        kv(g, 544, "ПАМЯТЬ · СВОБОДНО", mem, mem == "—", false);

        section(g, 600, "ДЕЙСТВИЯ");
        button(g, 628, "ЗАБЛОКИРОВАТЬ СЕЙЧАС");
        button(g, 684, "ВЫКЛЮЧИТЬ…");

        // Two long-standing caveats, as notes instead of two more 56 px rows:
        // the screen has no room left for rows above the footer.
        g.text(24, 740, "Сон не подтверждён: wakeup-источников нет",
               11, theme.dim);

        std::string foot = !b.valid ? "ПИТАНИЕ · нет данных"
                         : (b.present ? "ПИТАНИЕ · АКБ" : "ПИТАНИЕ · без АКБ");
        g.text(24, 781, foot, 11, theme.dim);
        g.text(456, 781, b.usb_online ? "USB подключён" : b.ac_online ? "адаптер подключён" : "",
               11, theme.dim, TF_RIGHT);

        if (picking) draw_picker(g);
    }

    bool tap(int x, int y) override {
        if (picking) {
            if (hit(x, y, 0, 32, 64, 64)) { picking = false; return true; }
            Cells c = cells();
            if (!govs.empty() && y >= c.y0 && y < c.y0 + c.rows * c.rh && x >= c.x0) {
                int col = (x - c.x0) / c.cw;
                int row = (y - c.y0) / c.rh;
                int idx = row * c.cols + col;
                if (col >= 0 && col < c.cols && idx >= 0 && idx < (int)govs.size()) {
                    choose(govs[idx]);
                    return true;
                }
            }
            return true;   // modal: swallow taps outside the cells
        }

        if (hit(x, y, 0, 32, 64, 64)) { app.back(); return true; }

        if (hit(x, y, 0, 432, 480, 56)) {
            if (govs.empty()) { app.toast("Список governor недоступен"); return true; }
            picking = true;
            return true;
        }

        if (hit(x, y, 0, 628, 480, 48)) {
            // Lock through the policy, otherwise the panel keeps the current
            // brightness and only the PIN screen is shown.
            power_policy.lock(app.now);
            app.open("lock");
            return true;
        }
        if (hit(x, y, 0, 684, 480, 48)) { app.open("power"); return true; }

        if (hit(x, y, 0, 292, 480, 56)) {
            app.toast("Ток и мощность не измеряются");
            return true;
        }
        return false;
    }

    bool key(int ksym, bool down) override {
        if (picking && down &&
            (ksym == XK_Escape || ksym == XK_BackSpace || ksym == XF86XK_Back)) {
            picking = false;
            return true;
        }
        return false;
    }
};

} // namespace

ScreenView *make_set_power() { return new Power(); }
