#include "battery.h"

#include <cassert>
#include <cstdlib>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

static void put(const std::string &path, const std::string &value) {
    std::ofstream f(path.c_str());
    f << value << '\n';
}
static void setup(const std::string &root) {
    mkdir(root.c_str(), 0700);
    mkdir((root + "/battery").c_str(), 0700);
    mkdir((root + "/usb").c_str(), 0700);
    mkdir((root + "/ac").c_str(), 0700);
    setenv("GRAPHITE_POWER_SUPPLY_DIR", root.c_str(), 1);
}
static void change_dir(const std::string &root, const std::string &name) {
    std::string p = root + "/" + name;
    setup(p);
}

int main() {
    char tmp[] = "/tmp/graphite-battery-XXXXXX";
    char *d = mkdtemp(tmp);
    assert(d);
    std::string root(d);
    setup(root);
    put(root + "/battery/present", "0");
    put(root + "/battery/capacity", "100");
    put(root + "/battery/status", "Full");
    put(root + "/battery/voltage_now", "4300000");
    put(root + "/usb/online", "0"); put(root + "/ac/online", "0");
    auto b = battery_read();
    assert(b.valid && !b.present && b.capacity == 100);

    change_dir(root, "charging");
    put(root + "/charging/battery/present", "1"); put(root + "/charging/battery/capacity", "74");
    put(root + "/charging/battery/status", "Charging"); put(root + "/charging/usb/online", "1");
    b = battery_read();
    assert(b.present && b.capacity == 74 && b.status == "Charging" && b.usb_online);
    change_dir(root, "full"); put(root + "/full/battery/present", "1"); put(root + "/full/battery/status", "Full");
    b = battery_read(); assert(b.status == "Full");
    change_dir(root, "discharging"); put(root + "/discharging/battery/present", "1");
    put(root + "/discharging/battery/status", "Discharging"); put(root + "/discharging/ac/online", "1");
    b = battery_read(); assert(b.status == "Discharging" && b.ac_online);

    change_dir(root, "missing"); put(root + "/missing/battery/present", "1");
    b = battery_read(); assert(b.capacity == -1 && b.voltage_uv == -1);
    change_dir(root, "junk"); put(root + "/junk/battery/present", "1");
    put(root + "/junk/battery/capacity", "garbage"); put(root + "/junk/battery/voltage_now", "12x");
    b = battery_read(); assert(b.capacity == -1 && b.voltage_uv == -1);

    // Threshold logic: pure function, no sysfs. Unknown/garbage capacity is
    // ignored and never changes the monitor state.
    BatteryMonitor unknown;
    assert(battery_step(unknown, -1, "Discharging") == BATTERY_ALERT_NONE);
    assert(battery_step(unknown, 101, "Discharging") == BATTERY_ALERT_NONE);
    assert(!unknown.warned_15 && !unknown.warned_5 && !unknown.poweroff_started);

    // 15 % fires once and re-arms only above 17 %.
    BatteryMonitor m15;
    assert(battery_step(m15, 16, "Discharging") == BATTERY_ALERT_NONE);
    assert(battery_step(m15, 15, "Discharging") == BATTERY_ALERT_WARN_15);
    assert(battery_step(m15, 14, "Discharging") == BATTERY_ALERT_NONE);
    assert(battery_step(m15, 17, "Discharging") == BATTERY_ALERT_NONE);
    assert(battery_step(m15, 18, "Discharging") == BATTERY_ALERT_NONE);
    assert(battery_step(m15, 15, "Discharging") == BATTERY_ALERT_WARN_15);

    // 5 % fires once and re-arms only above 7 %; the 15 % flag stays set.
    BatteryMonitor m5;
    assert(battery_step(m5, 15, "Discharging") == BATTERY_ALERT_WARN_15);
    assert(battery_step(m5, 8, "Discharging") == BATTERY_ALERT_NONE);
    assert(battery_step(m5, 7, "Discharging") == BATTERY_ALERT_NONE);
    assert(battery_step(m5, 5, "Discharging") == BATTERY_ALERT_WARN_5);
    assert(battery_step(m5, 4, "Discharging") == BATTERY_ALERT_NONE);
    assert(battery_step(m5, 7, "Discharging") == BATTERY_ALERT_NONE);
    assert(battery_step(m5, 8, "Discharging") == BATTERY_ALERT_NONE);
    assert(battery_step(m5, 5, "Discharging") == BATTERY_ALERT_WARN_5);

    // A jump 20 % -> 4 % crosses both levels in one step.
    BatteryMonitor jump;
    assert(battery_step(jump, 20, "Discharging") == BATTERY_ALERT_NONE);
    assert(battery_step(jump, 4, "Discharging") ==
           (BATTERY_ALERT_WARN_15 | BATTERY_ALERT_WARN_5));

    // <= 2 % powers off unless charging/full; the guard is one-shot.
    BatteryMonitor mp;
    assert(battery_step(mp, 2, "Charging") ==
           (BATTERY_ALERT_WARN_15 | BATTERY_ALERT_WARN_5));
    assert(!mp.poweroff_started);
    assert(battery_step(mp, 2, "Full") == BATTERY_ALERT_NONE);
    assert(!mp.poweroff_started);
    assert(battery_step(mp, 2, "Discharging") == BATTERY_ALERT_POWEROFF);
    assert(battery_step(mp, 2, "Discharging") == BATTERY_ALERT_NONE);
    assert(battery_step(mp, 3, "Discharging") == BATTERY_ALERT_NONE);
    assert(battery_step(mp, 2, "Not charging") == BATTERY_ALERT_NONE);

    BatteryMonitor mn;
    assert(battery_step(mn, 2, "Not charging") ==
           (BATTERY_ALERT_WARN_15 | BATTERY_ALERT_WARN_5 | BATTERY_ALERT_POWEROFF));
    return 0;
}
