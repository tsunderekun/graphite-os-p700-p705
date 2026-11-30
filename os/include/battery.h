#pragma once

#include <string>

struct BatteryInfo {
    bool present = false;
    int capacity = -1;
    std::string status;
    long long voltage_uv = -1;
    bool usb_online = false;
    bool ac_online = false;
    bool valid = false;
};

// Read-only snapshot of power_supply sysfs. Results are cached for 2 seconds.
BatteryInfo battery_read();

// Events from battery_step(), ORed together when several levels are crossed at
// once (e.g. 20 % -> 4 %). POWEROFF is a one-shot decision.
enum BatteryAlert {
    BATTERY_ALERT_NONE = 0,
    BATTERY_ALERT_WARN_15 = 1 << 0,
    BATTERY_ALERT_WARN_5 = 1 << 1,
    BATTERY_ALERT_POWEROFF = 1 << 2,
};

struct BatteryMonitor {
    bool warned_15 = false;
    bool warned_5 = false;
    bool poweroff_started = false;
};

// Pure threshold logic, no sysfs: 15 % / 5 % warnings fire once per crossing
// and re-arm above threshold + 2 %, poweroff fires once at <= 2 % unless the
// battery is Charging or Full. capacity < 0 (unreadable) changes nothing.
int battery_step(BatteryMonitor &m, int capacity, const std::string &status);
