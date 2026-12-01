#include "wifi_connect.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

using namespace wificonnect;

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                           \
    do {                                                                      \
        checks++;                                                             \
        if (!(cond)) {                                                        \
            failures++;                                                       \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                     \
    } while (0)

static bool same(const std::string &a, const char *b) { return a == b; }
static bool same(const std::string &a, const std::string &b) { return a == b; }

static void test_security() {
    SecurityFlags f;
    CHECK(classify(f) == Security::Open);

    f.encrypted = true;
    CHECK(classify(f) == Security::Wep);

    f.wpa2 = true;
    f.psk = true;
    CHECK(classify(f) == Security::Wpa2Psk);

    f.eap = true;
    CHECK(classify(f) == Security::Enterprise);

    SecurityFlags sae;
    sae.encrypted = true;
    sae.wpa2 = true;
    sae.sae = true;
    CHECK(classify(sae) == Security::Wpa3Sae);

    SecurityFlags transition;
    transition.encrypted = true;
    transition.wpa2 = true;
    transition.sae = true;
    transition.psk = true;
    CHECK(classify(transition) == Security::Wpa2Psk);

    SecurityFlags wpa1;
    wpa1.encrypted = true;
    wpa1.wpa = true;
    wpa1.psk = true;
    CHECK(classify(wpa1) == Security::WpaPsk);

    std::string cell =
        "ESSID:\"Office-5G\"\n"
        "Encryption key:on\n"
        "IE: IEEE 802.11i/WPA2 Version 1\n"
        "    Authentication Suites (1) : SAE\n";
    SecurityFlags cf = flags_from_cell(cell);
    CHECK(cf.encrypted && cf.wpa2 && cf.sae && !cf.psk);
    CHECK(classify(cf) == Security::Wpa3Sae);

    std::string ent =
        "ESSID:\"Corp\"\nEncryption key:on\n"
        "IE: IEEE 802.11i/WPA2 Version 1\n"
        "    Authentication Suites (1) : 802.1X\n";
    CHECK(classify(flags_from_cell(ent)) == Security::Enterprise);

    // iwlist reports the SAE auth suite as "unknown (8)" on the stock driver.
    std::string sae8 =
        "ESSID:\"localtest\"\nEncryption key:on\n"
        "IE: IEEE 802.11i/WPA2 Version 1\n"
        "    Authentication Suites (1) : unknown (8)\n";
    SecurityFlags f8 = flags_from_cell(sae8);
    CHECK(f8.sae && !f8.psk && !f8.eap);
    CHECK(classify(f8) == Security::Wpa3Sae);

    std::string owe18 =
        "ESSID:\"Cafe-OWE\"\nEncryption key:on\n"
        "IE: IEEE 802.11i/WPA2 Version 1\n"
        "    Authentication Suites (1) : unknown (18)\n";
    SecurityFlags fo = flags_from_cell(owe18);
    CHECK(fo.owe && !fo.psk && !fo.sae);
    CHECK(classify(fo) == Security::Owe);
    CHECK(!can_connect(Security::Owe));

    std::string wep = "ESSID:\"Old\"\nEncryption key:on\n";
    CHECK(classify(flags_from_cell(wep)) == Security::Wep);
}

static void test_scan() {
    std::string text =
        "wlan0     Scan completed :\n"
        "          Cell 01 - Address: 50:FF:20:8D:55:92\n"
        "                    Quality=62/70  Signal level=-48 dBm\n"
        "                    Encryption key:on\n"
        "                    ESSID:\"/dev/kunetska/keenetic\"\n"
        "                    IE: IEEE 802.11i/WPA2 Version 1\n"
        "                        Authentication Suites (1) : PSK\n"
        "          Cell 02 - Address: 00:11:22:33:44:55\n"
        "                    Quality=40/70  Signal level=-70 dBm\n"
        "                    Encryption key:off\n"
        "                    ESSID:\"FreeCity\"\n"
        "          Cell 03 - Address: 00:11:22:33:44:66\n"
        "                    Signal level=-60 dBm\n"
        "                    Encryption key:on\n"
        "                    ESSID:\"\"\n"
        "          Cell 04 - Address: 00:11:22:33:44:77\n"
        "                    Signal level=-75 dBm\n"
        "                    Encryption key:on\n"
        "                    ESSID:\"/dev/kunetska/keenetic\"\n";
    std::vector<ScanEntry> v = parse_scan(text);
    CHECK(v.size() == 2);
    CHECK(same(v[0].ssid, "/dev/kunetska/keenetic"));
    CHECK(v[0].has_level && v[0].level == -48);
    CHECK(v[0].security == Security::Wpa2Psk);
    CHECK(same(v[1].ssid, "FreeCity"));
    CHECK(v[1].security == Security::Open);

    std::vector<ScanEntry> capped = parse_scan(text, 1);
    CHECK(capped.size() == 1);
}

static void test_saved_and_status() {
    std::string nets =
        "network id / ssid / bssid / flags\n"
        "0\t/dev/kunetska/keenetic\tany\t[CURRENT]\n"
        "1\tNeighbor\tany\t[DISABLED]\n"
        "2\tTemp\tany\t[TEMP-DISABLED]\n";
    std::vector<SavedNetwork> v = parse_list_networks(nets);
    CHECK(v.size() == 3);
    CHECK(v[0].id == 0 && v[0].current && !v[0].disabled);
    CHECK(v[1].disabled && !v[1].temp_disabled);
    CHECK(v[2].temp_disabled);

    WpaStatus s = parse_status("wpa_state=COMPLETED\nssid=Home\nbssid=aa:bb\n");
    CHECK(same(s.wpa_state, "COMPLETED"));
    CHECK(same(s.ssid, "Home"));
}

static void test_helpers() {
    CHECK(same(quote_ssid("my net"), "\"my net\""));
    CHECK(same(quote_ssid("a\"b\\c"), "\"a\\\"b\\\\c\""));
    CHECK(same(quote_ssid(std::string("a\nb")), "\"a?b\""));

    std::string hex(64, 'a');
    CHECK(is_psk_hex(hex));
    CHECK(!is_psk_hex(hex.substr(0, 63)));
    CHECK(!is_psk_hex(std::string(64, 'z')));
    CHECK(passphrase_ok(hex));
    CHECK(passphrase_ok("12345678"));
    CHECK(!passphrase_ok("1234567"));
    CHECK(!passphrase_ok("1234567\n"));

    std::string out =
        "network={\n\tssid=\"x\"\n\t#psk=\"secret\"\n\tpsk=" + hex + "\n}\n";
    CHECK(same(parse_wpa_passphrase(out), hex));
    CHECK(parse_wpa_passphrase("network={\n}\n").empty());

    CHECK(normalize_psk("").empty());
    CHECK(normalize_psk("not-hex").empty());
    CHECK(same(normalize_psk(hex + "\n"), hex));

    std::string s = "secret-value";
    wipe(s);
    CHECK(s.empty());
}

static void test_plan() {
    std::vector<SavedNetwork> saved;
    SavedNetwork a;
    a.id = 0;
    a.ssid = "Home";
    a.current = true;
    a.flags = "[CURRENT]";
    saved.push_back(a);

    Plan p = plan_connect("Home", Security::Wpa2Psk, false, false, saved);
    CHECK(p.action == Plan::Action::SelectExisting);
    CHECK(p.existing_id == 0 && p.existing_current);
    CHECK(p.need_psk);

    p = plan_connect("Home", Security::Wpa2Psk, false, true, saved);
    CHECK(p.action == Plan::Action::AddNew);
    CHECK(p.existing_id == 0);

    p = plan_connect("New", Security::Wpa2Psk, false, true, saved);
    CHECK(p.action == Plan::Action::AddNew);
    CHECK(p.existing_id == -1);

    p = plan_connect("Open", Security::Open, false, false, saved);
    CHECK(p.action == Plan::Action::AddNew);
    CHECK(!p.need_psk);

    p = plan_connect("Hidden", Security::Wpa2Psk, true, true, saved);
    CHECK(p.action == Plan::Action::AddNew);
    CHECK(p.hidden);

    p = plan_connect("Office", Security::Wpa3Sae, false, true, saved);
    CHECK(p.action == Plan::Action::NoAction);
    CHECK(!p.reason.empty());
    CHECK(!can_connect(Security::Wep));
    CHECK(can_connect(Security::WpaPsk));
}

static void test_command() {
    Command c;
    CHECK(c.start({"/bin/echo", "hello", "world"}, 2000, 1000));
    unsigned now = 1000;
    for (int i = 0; i < 200 && !c.finished(); i++) {
        c.poll(now);
        if (!c.finished()) {
            now += 10;
            usleep(5000);
        }
    }
    CHECK(c.finished());
    CHECK(c.exit_code() == 0);
    CHECK(!c.timed_out());
    CHECK(c.output().find("hello world") != std::string::npos);

    CHECK(c.start({"/bin/false"}, 2000, now));
    for (int i = 0; i < 200 && !c.finished(); i++) {
        c.poll(now);
        if (!c.finished()) {
            now += 10;
            usleep(5000);
        }
    }
    CHECK(c.finished() && c.exit_code() == 1);

    CHECK(c.start({"/bin/cat"}, 2000, now, "stdin-data\n"));
    for (int i = 0; i < 200 && !c.finished(); i++) {
        c.poll(now);
        if (!c.finished()) {
            now += 10;
            usleep(5000);
        }
    }
    CHECK(c.finished() && c.output().find("stdin-data") != std::string::npos);

    CHECK(c.start({"/bin/sleep", "5"}, 100, now));
    unsigned t = now;
    bool done = false;
    for (int i = 0; i < 200 && !done; i++) {
        done = c.poll(t);
        if (!done) {
            t += 50;
            usleep(5000);
        }
    }
    CHECK(done);
    CHECK(c.timed_out());
    CHECK(c.exit_code() == -1);
}

// ---------------------------------------------------- connector integration
// A fake wpa_cli/wpa_passphrase on PATH exercises the whole state machine
// without a phone: add/select, success, wrong password, cancel and restore.

static bool write_text(const std::string &path, const std::string &text) {
    FILE *f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    std::fclose(f);
    return ok;
}

static std::string read_text(const std::string &path) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return std::string();
    std::string out;
    char b[1024];
    size_t n = 0;
    while ((n = std::fread(b, 1, sizeof(b), f)) > 0) out.append(b, n);
    std::fclose(f);
    return out;
}

static const char *kFakeWpaCli =
    "#!/bin/sh\n"
    "d=$FAKE_DIR\n"
    "echo \"$*\" >>\"$d/log\"\n"
    "while [ $# -gt 0 ]; do\n"
    "  case \"$1\" in -p|-i) shift 2 ;; *) break ;; esac\n"
    "done\n"
    "cmd=$1; shift\n"
    "case \"$cmd\" in\n"
    "  list_networks)\n"
    "    while IFS= read -r l; do printf '%s\\n' \"$l\"; done <\"$d/networks\" ;;\n"
    "  add_network) echo 1 ;;\n"
    "  set_network) echo OK ;;\n"
    "  select_network)\n"
    "    echo \"$1\" >\"$d/current\"\n"
    "    if [ -e \"$d/authfail\" ]; then\n"
    "      printf 'wpa_state=4WAY_HANDSHAKE\\n' >\"$d/state\"\n"
    "    else\n"
    "      printf 'wpa_state=COMPLETED\\n' >\"$d/state\"\n"
    "    fi\n"
    "    echo OK ;;\n"
    "  enable_network) echo OK ;;\n"
    "  save_config) echo OK ;;\n"
    "  remove_network) echo OK ;;\n"
    "  status)\n"
    "    while IFS= read -r l; do printf '%s\\n' \"$l\"; done <\"$d/state\"\n"
    "    if [ -f \"$d/ssid\" ]; then\n"
    "      IFS= read -r s <\"$d/ssid\"; printf 'ssid=%s\\n' \"$s\"\n"
    "    fi ;;\n"
    "  *) echo FAIL ;;\n"
    "esac\n";

static const char *kFakePassphrase =
    "#!/bin/sh\n"
    "echo \"wpa_passphrase $1\" >>\"$FAKE_DIR/log\"\n"
    "printf 'network={\\n\\tpsk=%s\\n}\\n' \"$FAKE_PSK\"\n";

static bool drive(wificonnect::Connector &c, unsigned &now, int iters = 4000) {
    for (int i = 0; i < iters; i++) {
        c.tick(now);
        if (!c.active()) return true;
        usleep(2000);
        now += 20;
    }
    return false;
}

static void fake_reset(const std::string &dir, const std::string &networks,
                       bool authfail, const std::string &ssid) {
    write_text(dir + "/networks", networks);
    write_text(dir + "/state", "wpa_state=DISCONNECTED\n");
    write_text(dir + "/log", "");
    write_text(dir + "/ssid", ssid + "\n");
    if (authfail) write_text(dir + "/authfail", "1");
    else unlink((dir + "/authfail").c_str());
}

// Real PBKDF2 helper check: python3 with secrets in the environment must
// produce the same PSK as the device test vector.
static void test_psk_vector() {
    std::string python = wificonnect::executable_path("python3");
    CHECK(!python.empty());
    if (python.empty()) return;

    wificonnect::Command c;
    unsigned now = 0;
    wificonnect::Command::Env env;
    env.emplace_back("GWPASS", "12345678");
    env.emplace_back("GWSSID", "RT-GPON-C348");
    CHECK(c.start(wificonnect::psk_python_argv(python), 20000, now,
                  std::string(), env));
    for (int i = 0; i < 2000 && !c.finished(); i++) {
        c.poll(now);
        if (!c.finished()) {
            usleep(5000);
            now += 20;
        }
    }
    CHECK(c.finished() && c.exit_code() == 0);
    CHECK(wificonnect::normalize_psk(c.output()) ==
          "879b83beb1045c69cc707805b2b02bc1b1308d8399546da0bfd3c792710777a7");
    CHECK(c.output().find("12345678") == std::string::npos);
    CHECK(c.output().find("RT-GPON") == std::string::npos);
    CHECK(wificonnect::secure_config_file());   // absent on host => true
}

static void test_connector() {
    const std::string dir = "/tmp/graphite-wifi-test";
    mkdir(dir.c_str(), 0700);
    write_text(dir + "/wpa_cli", kFakeWpaCli);
    write_text(dir + "/wpa_passphrase", kFakePassphrase);
    chmod((dir + "/wpa_cli").c_str(), 0755);
    chmod((dir + "/wpa_passphrase").c_str(), 0755);
    setenv("FAKE_DIR", dir.c_str(), 1);
    setenv("FAKE_PSK",
           "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
           1);
    // Fake bin only: no python3 here, so the tests exercise the last-resort
    // wpa_passphrase fallback (its scripts use shell builtins only).
    setenv("PATH", dir.c_str(), 1);

    const std::string header = "network id / ssid / bssid / flags\n";

    // 1. New WPA2 network: add -> hash -> configure -> select -> wait.
    fake_reset(dir, header, false, "NewNet");
    {
        wificonnect::Connector c;
        unsigned now = 1000;
        CHECK(c.begin("NewNet", Security::Wpa2Psk, false, "secret123", now));
        CHECK(drive(c, now));
        CHECK(c.outcome().done);
        CHECK(c.outcome().result == wificonnect::Connector::Result::Connected);
        std::string log = read_text(dir + "/log");
        CHECK(log.find("add_network") != std::string::npos);
        CHECK(log.find("wpa_passphrase NewNet") != std::string::npos);
        CHECK(log.find("set_network 1 ssid \"NewNet\"") != std::string::npos);
        CHECK(log.find("set_network 1 psk 0123456789abcdef") != std::string::npos);
        CHECK(log.find("select_network 1") != std::string::npos);
        CHECK(log.find("enable_network 1") != std::string::npos);
        CHECK(log.find("save_config") != std::string::npos);
    }

    // 2. Wrong password: handshake seen, cleanup removes the new network and
    //    selects the previously current one again.
    fake_reset(dir,
               header + "0\tHome\tany\t[CURRENT]\n", true, "NewNet");
    {
        wificonnect::Connector c;
        unsigned now = 5000;
        CHECK(c.begin("NewNet", Security::Wpa2Psk, false, "wrongpass", now));
        CHECK(drive(c, now));
        CHECK(c.outcome().result == wificonnect::Connector::Result::AuthFailed);
        std::string log = read_text(dir + "/log");
        CHECK(log.find("remove_network 1") != std::string::npos);
        CHECK(log.find("select_network 0") != std::string::npos);
        CHECK(log.find("enable_network 0") != std::string::npos);
    }

    // 3. Cancel after configuration: the new network is removed and the old
    //    selection is restored.
    fake_reset(dir,
               header + "0\tHome\tany\t[CURRENT]\n", false, "NewNet");
    {
        wificonnect::Connector c;
        unsigned now = 9000;
        CHECK(c.begin("NewNet", Security::Wpa2Psk, false, "secret123", now));
        for (int i = 0; i < 400; i++) {
            c.tick(now);
            if (read_text(dir + "/log").find("set_network 1 ssid") !=
                std::string::npos)
                break;
            usleep(2000);
            now += 20;
        }
        c.cancel(now);
        CHECK(drive(c, now));
        CHECK(c.outcome().result == wificonnect::Connector::Result::Cancelled);
        std::string log = read_text(dir + "/log");
        CHECK(log.find("remove_network 1") != std::string::npos);
        CHECK(log.find("select_network 0") != std::string::npos);
    }

    // 4. Saved network, empty password: no add_network, just reuse.
    fake_reset(dir,
               header + "0\tHome\tany\t[CURRENT]\n", false, "Home");
    {
        wificonnect::Connector c;
        unsigned now = 13000;
        CHECK(c.begin("Home", Security::Wpa2Psk, false, "", now));
        CHECK(drive(c, now));
        CHECK(c.outcome().result == wificonnect::Connector::Result::Connected);
        std::string log = read_text(dir + "/log");
        CHECK(log.find("add_network") == std::string::npos);
        CHECK(log.find("select_network 0") == std::string::npos);
    }

    // 5. Hidden open network: scan_ssid 1 + key_mgmt NONE, no passphrase.
    fake_reset(dir, header, false, "Hidden");
    {
        wificonnect::Connector c;
        unsigned now = 17000;
        CHECK(c.begin("Hidden", Security::Open, true, "", now));
        CHECK(drive(c, now));
        CHECK(c.outcome().result == wificonnect::Connector::Result::Connected);
        std::string log = read_text(dir + "/log");
        CHECK(log.find("set_network 1 key_mgmt NONE") != std::string::npos);
        CHECK(log.find("set_network 1 scan_ssid 1") != std::string::npos);
    }

    // 6. Hash failures: no python3, empty output, non-hex, rc != 0. Without a
    //    wpa_passphrase fallback each must end in ConfigError and never leak
    //    the passphrase into the UI detail.
    auto hash_case = [&](const char *python_script, const char *needle) {
        unlink((dir + "/python3").c_str());
        unlink((dir + "/wpa_passphrase").c_str());
        if (python_script) {
            write_text(dir + "/python3", python_script);
            chmod((dir + "/python3").c_str(), 0755);
        }
        fake_reset(dir, header, false, "NewNet");
        wificonnect::Connector c;
        unsigned now = 21000;
        CHECK(c.begin("NewNet", Security::Wpa2Psk, false, "secret123", now));
        CHECK(drive(c, now));
        CHECK(c.outcome().result ==
              wificonnect::Connector::Result::ConfigError);
        CHECK(c.outcome().detail.find(needle) != std::string::npos);
        CHECK(c.outcome().detail.find("secret123") == std::string::npos);
    };
    hash_case(nullptr, "нет python3");
    hash_case("#!/bin/sh\nexit 0\n", "python3");
    hash_case("#!/bin/sh\nprintf 'zzzz\\n'\nexit 0\n", "python3");
    hash_case("#!/bin/sh\nexit 1\n", "python3");
}


int main() {
    test_security();
    test_scan();
    test_saved_and_status();
    test_helpers();
    test_plan();
    test_command();
    test_psk_vector();
    test_connector();
    if (failures) {
        std::printf("%d/%d checks failed\n", failures, checks);
        return 1;
    }
    std::printf("ok: %d checks\n", checks);
    return 0;
}
