#include "battery.h"

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <string>

namespace {
std::string base_dir() {
    const char *env = std::getenv("GRAPHITE_POWER_SUPPLY_DIR");
    return env && *env ? env : "/sys/class/power_supply";
}

bool read_text(const std::string &path, std::string &out) {
    std::ifstream f(path.c_str());
    if (!f || !std::getline(f, out)) return false;
    while (!out.empty() && (out.back() == '\r' || out.back() == ' ' || out.back() == '\t'))
        out.pop_back();
    size_t first = out.find_first_not_of(" \t");
    if (first == std::string::npos) out.clear();
    else if (first) out.erase(0, first);
    return !out.empty();
}

bool read_integer(const std::string &path, long long &value) {
    std::string s;
    if (!read_text(path, s) || s.empty()) return false;
    errno = 0;
    char *end = nullptr;
    long long n = std::strtoll(s.c_str(), &end, 10);
    if (errno || end == s.c_str() || *end != '\0') return false;
    value = n;
    return true;
}

bool read_online(const std::string &path) {
    long long n = 0;
    return read_integer(path, n) && n == 1;
}
}

BatteryInfo battery_read() {
    using Clock = std::chrono::steady_clock;
    static BatteryInfo cached;
    static Clock::time_point at{};
    static std::string cached_dir;
    std::string dir = base_dir();
    auto now = Clock::now();
    if (dir == cached_dir && at != Clock::time_point{} && now - at < std::chrono::seconds(2))
        return cached;

    BatteryInfo result;
    std::string s;
    long long n;
    const std::string batt = dir + "/battery";
    bool has_present = read_integer(batt + "/present", n);
    result.present = has_present && n == 1;
    bool has_capacity = read_integer(batt + "/capacity", n);
    if (has_capacity && n >= 0 && n <= 100) result.capacity = static_cast<int>(n);
    read_text(batt + "/status", result.status);
    if (read_integer(batt + "/voltage_now", n) && n > 0)
        result.voltage_uv = n;
    result.usb_online = read_online(dir + "/usb/online");
    result.ac_online = read_online(dir + "/ac/online");
    result.valid = has_present || has_capacity || !result.status.empty() || result.voltage_uv > 0;

    cached = result;
    cached_dir = dir;
    at = now;
    return result;
}

int battery_step(BatteryMonitor &m, int capacity, const std::string &status) {
    // No capacity file or garbage: never invent a level or fire an alert.
    if (capacity < 0 || capacity > 100) return BATTERY_ALERT_NONE;

    int alerts = BATTERY_ALERT_NONE;
    // Re-arm a warning only after a clear recovery, so sensor jitter around a
    // threshold cannot repeat the same toast every poll.
    if (capacity > 17) m.warned_15 = false;
    if (capacity > 7) m.warned_5 = false;
    if (capacity <= 15 && !m.warned_15) {
        m.warned_15 = true;
        alerts |= BATTERY_ALERT_WARN_15;
    }
    if (capacity <= 5 && !m.warned_5) {
        m.warned_5 = true;
        alerts |= BATTERY_ALERT_WARN_5;
    }
    if (capacity <= 2 && !m.poweroff_started &&
        status != "Charging" && status != "Full") {
        m.poweroff_started = true;
        alerts |= BATTERY_ALERT_POWEROFF;
    }
    return alerts;
}
