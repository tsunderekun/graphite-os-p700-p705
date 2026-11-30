// S1 "Питание" — battery/source facts, CPU state, lock and power off.
// The USB-economy switch and the frequency limit only wrote settings keys and
// changed nothing, so they are gone; the real sysfs values stay.
#include "graphite.h"
#include "battery.h"
#include "power_policy.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>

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

std::string cpu_gov() {
    std::string s = rd("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor");
    return s.empty() ? "—" : s;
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

void kv(Gfx &g, int y, const char *k, const std::string &v, bool muted, bool first) {
    if (!first) g.hline(0, y, g.cv.w, theme.line2);
    g.text(24, y + 8, g.fit(k, 12, 150), 12, theme.dim);
    g.text(184, y + 5, g.fit(v, 16, 272), 16, muted ? theme.dim : theme.fg);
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

    Power() { refresh(); }

    const char *id() const override { return "set-power"; }

    void refresh() {
        pwr = read_power();
        freq = cpu_freq();
        gov = cpu_gov();
        load = load_text();
        mem = mem_text();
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
        kv(g, 432, "GOVERNOR", gov, gov == "—", false);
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
    }

    bool tap(int x, int y) override {
        if (hit(x, y, 0, 32, 64, 64)) { app.back(); return true; }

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
};

} // namespace

ScreenView *make_set_power() { return new Power(); }
