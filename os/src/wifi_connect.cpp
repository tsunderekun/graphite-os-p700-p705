#include "wifi_connect.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace wificonnect {

namespace {

const char *kCtrl = "/run/wpa_supplicant_manual";
const char *kIface = "wlan0";
// While this file is fresh the supervisor must not force reassociation: a
// hidden-network connect legitimately stays in SCANNING for a while, and
// enable_network all would abort it and fall back to another saved network.
const char *kBusy = "/run/wifi-connect.busy";

void mark_busy(bool on) {
    if (!on) {
        unlink(kBusy);
        return;
    }
    FILE *f = std::fopen(kBusy, "wb");
    if (!f) return;
    std::fprintf(f, "%ld\n", (long)std::time(nullptr));
    std::fclose(f);
}
const size_t kOutputCap = 64 * 1024;

std::string lower_copy(const std::string &s) {
    std::string o = s;
    for (char &c : o)
        if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
    return o;
}

bool icontains(const std::string &hay, const char *needle) {
    return lower_copy(hay).find(needle) != std::string::npos;
}

std::string trim(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
        a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' ||
                     s[b - 1] == '\n'))
        b--;
    return s.substr(a, b - a);
}

int first_int(const std::string &s) {
    size_t i = 0;
    while (i < s.size() && (s[i] < '0' || s[i] > '9') && s[i] != '-') i++;
    if (i >= s.size()) return -1;
    long v = std::strtol(s.c_str() + i, nullptr, 10);
    if (v < 0 || v > 100000) return -1;
    return (int)v;
}

bool has_fail(const std::string &s) {
    std::string t = trim(s);
    return t.rfind("FAIL", 0) == 0;
}

bool hex_digit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
           (c >= 'A' && c <= 'F');
}

std::string tmp_template(const char *name) {
    const char *dir = std::getenv("TMPDIR");
    if (!dir || !*dir) dir = "/tmp";
    return std::string(dir) + "/" + name + "-XXXXXX";
}

int make_temp(const char *name, std::string &path) {
    std::string t = tmp_template(name);
    std::vector<char> buf(t.begin(), t.end());
    buf.push_back('\0');
    int fd = mkstemp(buf.data());
    if (fd < 0) return -1;
    path.assign(buf.data());
    return fd;
}

bool write_all(int fd, const char *p, size_t n) {
    while (n > 0) {
        ssize_t w = write(fd, p, n);
        if (w < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        p += (size_t)w;
        n -= (size_t)w;
    }
    return true;
}

void wipe_steps(std::vector<std::vector<std::string>> &v) {
    for (std::vector<std::string> &row : v)
        for (std::string &s : row) wipe(s);
    v.clear();
}

std::string connected_detail(bool save_failed, bool secure) {
    std::string d =
        save_failed ? "подключено · конфиг не сохранён" : "подключено";
    if (!secure) d += " · права конфига не исправлены";
    return d;
}

} // namespace

// ------------------------------------------------------------------ security

SecurityFlags flags_from_cell(const std::string &cell_text) {
    SecurityFlags f;
    size_t pos = 0;
    while (pos <= cell_text.size()) {
        size_t e = cell_text.find('\n', pos);
        if (e == std::string::npos) e = cell_text.size();
        std::string line = cell_text.substr(pos, e - pos);
        if (icontains(line, "encryption key:on")) f.encrypted = true;
        if (icontains(line, "ie: wpa version 1")) f.wpa = true;
        if (icontains(line, "wpa2") || icontains(line, "802.11i") ||
            icontains(line, "ie: wpa3"))
            f.wpa2 = true;
        if (icontains(line, "ie: wpa3")) f.sae = true;
        if (icontains(line, "authentication suites")) {
            // iwlist prints the SAE auth suite (8) and OWE (18) as
            // "unknown (N)" on this driver; without this an OWE AP looked
            // like plain WPA2-PSK and asked for a password.
            if (icontains(line, "sae") || icontains(line, "unknown (8)"))
                f.sae = true;
            if (icontains(line, "owe") || icontains(line, "unknown (18)"))
                f.owe = true;
            if (icontains(line, "psk")) f.psk = true;
            if (icontains(line, "802.1x") || icontains(line, "eap")) f.eap = true;
        }
        if (e >= cell_text.size()) break;
        pos = e + 1;
    }
    return f;
}

Security classify(const SecurityFlags &f) {
    if (f.eap) return Security::Enterprise;
    if (f.sae && !f.psk) return Security::Wpa3Sae;
    if (f.owe && !f.psk && !f.sae) return Security::Owe;
    if (!f.encrypted && !f.wpa && !f.wpa2 && !f.sae && !f.owe)
        return Security::Open;
    if (f.wpa2) return Security::Wpa2Psk;
    if (f.wpa) return Security::WpaPsk;
    if (f.encrypted) return Security::Wep;
    return Security::Unknown;
}

const char *security_label(Security s) {
    switch (s) {
    case Security::Open: return "открытая";
    case Security::WpaPsk: return "WPA-PSK";
    case Security::Wpa2Psk: return "WPA2-PSK";
    case Security::Wpa3Sae: return "WPA3-SAE";
    case Security::Owe: return "OWE";
    case Security::Wep: return "WEP";
    case Security::Enterprise: return "802.1X";
    case Security::Unknown: break;
    }
    return "неизвестно";
}

bool can_connect(Security s) {
    return s == Security::Open || s == Security::WpaPsk ||
           s == Security::Wpa2Psk;
}

// --------------------------------------------------------------------- scan

std::vector<ScanEntry> parse_scan(const std::string &text, size_t max_entries) {
    std::vector<ScanEntry> out;
    std::string cell;
    auto flush = [&]() {
        if (cell.empty()) return;
        std::string essid;
        size_t p = cell.find("ESSID:\"");
        if (p != std::string::npos) {
            p += 7;
            size_t q = cell.find('"', p);
            if (q != std::string::npos) essid = cell.substr(p, q - p);
        }
        if (!essid.empty()) {
            ScanEntry e;
            e.ssid = essid;
            size_t s = cell.find("Signal level=");
            if (s != std::string::npos) {
                e.level = std::atoi(cell.c_str() + s + 13);
                e.has_level = true;
            }
            e.security = classify(flags_from_cell(cell));
            bool merged = false;
            for (ScanEntry &u : out) {
                if (u.ssid != e.ssid) continue;
                merged = true;
                if (e.has_level && (!u.has_level || e.level > u.level)) {
                    u.level = e.level;
                    u.has_level = true;
                    u.security = e.security;
                }
                break;
            }
            if (!merged) out.push_back(e);
        }
        cell.clear();
    };

    size_t pos = 0;
    while (pos <= text.size()) {
        size_t e = text.find('\n', pos);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(pos, e - pos);
        if (line.find("Cell ") != std::string::npos) {
            flush();
            cell = line;
            cell += '\n';
        } else if (!cell.empty()) {
            cell += line;
            cell += '\n';
        }
        if (e >= text.size()) break;
        pos = e + 1;
    }
    flush();

    std::sort(out.begin(), out.end(), [](const ScanEntry &a, const ScanEntry &b) {
        if (a.has_level != b.has_level) return a.has_level > b.has_level;
        return a.level > b.level;
    });
    if (out.size() > max_entries) out.resize(max_entries);
    return out;
}

// ------------------------------------------------------------- wpa_cli text

std::vector<SavedNetwork> parse_list_networks(const std::string &text) {
    std::vector<SavedNetwork> out;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t e = text.find('\n', pos);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(pos, e - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find("network id") == std::string::npos && !trim(line).empty()) {
            std::vector<std::string> f;
            size_t p = 0;
            while (p <= line.size()) {
                size_t t = line.find('\t', p);
                if (t == std::string::npos) t = line.size();
                f.push_back(line.substr(p, t - p));
                if (t >= line.size()) break;
                p = t + 1;
            }
            int id = f.size() >= 2 ? first_int(f[0]) : -1;
            if (id >= 0 && f.size() >= 4) {
                SavedNetwork n;
                n.id = id;
                n.ssid = f[1];
                n.bssid = f[2];
                for (size_t i = 3; i < f.size(); i++) {
                    if (!n.flags.empty()) n.flags += " ";
                    n.flags += f[i];
                }
                n.temp_disabled = n.flags.find("TEMP-DISABLED") != std::string::npos;
                n.disabled = !n.temp_disabled &&
                             n.flags.find("[DISABLED]") != std::string::npos;
                n.current = n.flags.find("[CURRENT]") != std::string::npos;
                out.push_back(n);
            }
        }
        if (e >= text.size()) break;
        pos = e + 1;
    }
    return out;
}

WpaStatus parse_status(const std::string &text) {
    WpaStatus s;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t e = text.find('\n', pos);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(pos, e - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq != std::string::npos) {
            std::string k = line.substr(0, eq);
            std::string v = line.substr(eq + 1);
            if (k == "wpa_state") s.wpa_state = v;
            else if (k == "ssid") s.ssid = v;
            else if (k == "bssid") s.bssid = v;
        }
        if (e >= text.size()) break;
        pos = e + 1;
    }
    return s;
}

// ------------------------------------------------------------------ helpers

std::string quote_ssid(const std::string &ssid) {
    std::string out = "\"";
    for (unsigned char c : ssid) {
        if (c == '\\' || c == '"') {
            out += '\\';
            out += (char)c;
        } else if (c < 0x20 || c == 0x7f) {
            out += '?';
        } else {
            out += (char)c;
        }
    }
    out += '"';
    return out;
}

bool is_psk_hex(const std::string &s) {
    if (s.size() != 64) return false;
    for (char c : s)
        if (!hex_digit(c)) return false;
    return true;
}

bool passphrase_ok(const std::string &s) {
    if (is_psk_hex(s)) return true;
    if (s.size() < 8 || s.size() > 63) return false;
    for (unsigned char c : s)
        if (c < 0x20 || c == 0x7f) return false;
    return true;
}

std::string parse_wpa_passphrase(const std::string &text) {
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t e = text.find('\n', pos);
        if (e == std::string::npos) e = text.size();
        std::string line = trim(text.substr(pos, e - pos));
        if (line.rfind("psk=", 0) == 0) {
            std::string v = line.substr(4);
            size_t sp = v.find_first_of(" \t");
            if (sp != std::string::npos) v.resize(sp);
            if (v.size() >= 2 && v.front() == '"' && v.back() == '"')
                v = v.substr(1, v.size() - 2);
            if (is_psk_hex(v)) return v;
        }
        if (e >= text.size()) break;
        pos = e + 1;
    }
    return std::string();
}

void wipe(std::string &s) {
    if (!s.empty()) {
        volatile char *p = &s[0];
        for (size_t i = 0; i < s.size(); i++) p[i] = 0;
    }
    s.clear();
}

std::string normalize_psk(const std::string &out) {
    std::string t = trim(out);
    return is_psk_hex(t) ? t : std::string();
}

std::string executable_path(const std::string &name) {
    if (name.empty()) return std::string();
    if (name.find('/') != std::string::npos)
        return access(name.c_str(), X_OK) == 0 ? name : std::string();
    const char *penv = std::getenv("PATH");
    if (!penv) return std::string();
    std::string path = penv;
    size_t pos = 0;
    while (pos <= path.size()) {
        size_t e = path.find(':', pos);
        if (e == std::string::npos) e = path.size();
        std::string dir = path.substr(pos, e - pos);
        if (!dir.empty()) {
            std::string cand = dir + "/" + name;
            if (access(cand.c_str(), X_OK) == 0) return cand;
        }
        if (e >= path.size()) break;
        pos = e + 1;
    }
    return std::string();
}

// PBKDF2-SHA1(passphrase, ssid, 4096, 32). The passphrase and SSID arrive in
// the environment of the child, never in argv. Output is one hex line.
const char *psk_python_script() {
    return "import os,hashlib\n"
           "s=os.environ.get('GWSSID','').encode()\n"
           "p=os.environ.get('GWPASS','').encode()\n"
           "print(hashlib.pbkdf2_hmac('sha1',p,s,4096,32).hex())\n";
}

std::vector<std::string> psk_python_argv(const std::string &python) {
    return {python, "-c", psk_python_script()};
}

bool secure_config_file() {
    const char *path = "/etc/wpa_supplicant_keenetic.conf";
    if (access(path, F_OK) != 0) return true;   // host/preview: nothing to fix
    return chmod(path, 0600) == 0;
}

Plan plan_connect(const std::string &ssid, Security sec, bool hidden,
                  bool password_changed,
                  const std::vector<SavedNetwork> &saved) {
    Plan p;
    p.ssid = ssid;
    p.security = sec;
    p.hidden = hidden;
    p.need_psk = sec != Security::Open;
    if (!can_connect(sec)) {
        p.reason = std::string(security_label(sec)) + " не поддерживается";
        return p;
    }
    for (const SavedNetwork &n : saved) {
        if (n.ssid == ssid) {
            p.existing_id = n.id;
            p.existing_current = n.current;
            break;
        }
    }
    if (p.existing_id >= 0 && !password_changed)
        p.action = Plan::Action::SelectExisting;
    else
        p.action = Plan::Action::AddNew;
    return p;
}

// --------------------------------------------------------------- command

Command::~Command() { clear(); }

bool Command::start(const std::vector<std::string> &argv, unsigned timeout_ms,
                    unsigned now_ms, const std::string &stdin_data,
                    const Env &env) {
    clear();
    if (argv.empty()) return false;

    std::string out_path;
    int out_fd = make_temp("graphite-wpa-out", out_path);
    if (out_fd < 0) return false;

    int in_fd = -1;
    std::string in_path;
    if (!stdin_data.empty()) {
        in_fd = make_temp("graphite-wpa-in", in_path);
        if (in_fd < 0) {
            close(out_fd);
            unlink(out_path.c_str());
            return false;
        }
        bool ok = write_all(in_fd, stdin_data.data(), stdin_data.size());
        if (ok && lseek(in_fd, 0, SEEK_SET) < 0) ok = false;
        if (!ok) {
            close(in_fd);
            unlink(in_path.c_str());
            close(out_fd);
            unlink(out_path.c_str());
            return false;
        }
    }

    std::vector<char *> av;
    av.reserve(argv.size() + 1);
    for (const std::string &s : argv) av.push_back(const_cast<char *>(s.c_str()));
    av.push_back(nullptr);

    pid_t pid = fork();
    if (pid < 0) {
        if (in_fd >= 0) {
            close(in_fd);
            unlink(in_path.c_str());
        }
        close(out_fd);
        unlink(out_path.c_str());
        return false;
    }
    if (pid == 0) {
        if (dup2(out_fd, STDOUT_FILENO) < 0 || dup2(out_fd, STDERR_FILENO) < 0)
            _exit(127);
        if (out_fd > STDERR_FILENO) close(out_fd);
        if (in_fd >= 0) {
            if (dup2(in_fd, STDIN_FILENO) < 0) _exit(127);
            if (in_fd > STDERR_FILENO) close(in_fd);
        } else {
            int n = open("/dev/null", O_RDONLY);
            if (n >= 0) {
                dup2(n, STDIN_FILENO);
                if (n > STDERR_FILENO) close(n);
            }
        }
        for (const auto &kv : env)
            setenv(kv.first.c_str(), kv.second.c_str(), 1);
        execvp(av[0], av.data());
        _exit(127);
    }

    close(out_fd);
    if (in_fd >= 0) {
        close(in_fd);
        unlink(in_path.c_str());   // the child keeps the fd, no path remains
    }

    pid_ = pid;
    started_ = now_ms;
    timeout_ = timeout_ms ? timeout_ms : 1;
    rc_ = 0;
    timed_out_ = false;
    wipe(output_);
    out_path_ = out_path;
    state_ = State::Running;
    return true;
}

bool Command::poll(unsigned now_ms) {
    if (state_ != State::Running) return false;
    int status = 0;
    pid_t r = waitpid(pid_, &status, WNOHANG);
    if (r == pid_) {
        int rc = 0;
        if (WIFEXITED(status)) rc = WEXITSTATUS(status);
        else if (WIFSIGNALED(status)) rc = 128 + WTERMSIG(status);
        finish(rc, false);
        return true;
    }
    if (now_ms >= started_ && now_ms - started_ >= timeout_) {
        kill(pid_, SIGKILL);
        while (waitpid(pid_, &status, 0) < 0 && errno == EINTR) {
        }
        finish(-1, true);
        return true;
    }
    return false;
}

void Command::cancel() {
    if (state_ != State::Running) return;
    kill(pid_, SIGKILL);
    int status = 0;
    while (waitpid(pid_, &status, 0) < 0 && errno == EINTR) {
    }
    finish(WIFEXITED(status) ? WEXITSTATUS(status) : -1, false);
}

void Command::clear() {
    cancel();
    wipe(output_);
    rc_ = 0;
    timed_out_ = false;
    state_ = State::Idle;
}

void Command::finish(int rc, bool timeout) {
    wipe(output_);
    if (!out_path_.empty()) {
        FILE *f = std::fopen(out_path_.c_str(), "rb");
        if (f) {
            char buf[4096];
            size_t n = 0;
            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
                size_t take = std::min(n, kOutputCap - output_.size());
                if (take) output_.append(buf, take);
                if (output_.size() >= kOutputCap) break;
            }
            std::fclose(f);
        }
        unlink(out_path_.c_str());
        out_path_.clear();
    }
    rc_ = rc;
    timed_out_ = timeout;
    pid_ = -1;
    state_ = State::Done;
}

// ------------------------------------------------------------- connector

Connector::~Connector() {
    wipe(pass_);
    wipe(psk_);
}

bool Connector::begin(const std::string &ssid, Security sec, bool hidden,
                      const std::string &passphrase, unsigned now_ms) {
    if (active()) return false;
    reset();
    if (!secure_config_file()) config_secure_ = false;
    now_ = now_ms;
    ssid_ = ssid;
    security_ = sec;
    hidden_ = hidden;
    pass_ = passphrase;
    outcome_ = Outcome();

    if (ssid_.empty()) {
        finish(Result::ConfigError, "пустой SSID");
        return true;
    }
    if (!can_connect(sec)) {
        finish(Result::Unsupported, std::string(security_label(sec)) + " не поддерживается");
        return true;
    }

    phase_ = Phase::Listing;
    stage_ = "проверяю сети…";
    mark_busy(true);
    start_list();
    return true;
}

void Connector::start_list() {
    ctrl_plain_ = false;
    start_cli({"list_networks"}, 4000);
    awaiting_ = true;
}

void Connector::start_add() {
    start_cli({"add_network"}, 4000);
    awaiting_ = true;
}

void Connector::start_hash() {
    // Primary: python3 PBKDF2, secrets in the child environment only.
    std::string python = executable_path("python3");
    if (!python.empty()) {
        Command::Env env;
        env.emplace_back("GWPASS", pass_);
        env.emplace_back("GWSSID", ssid_);
        bool ok = command_.start(psk_python_argv(python), 10000, now_,
                                 std::string(), env);
        for (auto &kv : env) wipe(kv.second);
        if (ok) {
            hash_engine_ = 1;
            awaiting_ = true;
            return;
        }
    }
    start_hash_fallback();
}

// Last resort only: the passphrase is visible in argv for the few
// milliseconds the child lives (root/owner can read /proc/<pid>/cmdline).
// The device's wpa_passphrase without an argument uses tcgetattr on stdin and
// fails when stdin is a file/pipe, so stdin is not an option either.
void Connector::start_hash_fallback() {
    std::string wp = executable_path("wpa_passphrase");
    if (wp.empty()) {
        wipe(pass_);
        fail(Result::ConfigError,
             "не удалось вычислить PSK: нет python3 и wpa_passphrase");
        return;
    }
    hash_engine_ = 2;
    hash_fallback_tried_ = true;
    bool ok = command_.start({wp, ssid_, pass_}, 5000, now_);
    wipe(pass_);
    if (!ok) {
        fail(Result::ConfigError,
             "не удалось вычислить PSK (wpa_passphrase: запуск)");
        return;
    }
    awaiting_ = true;
}

void Connector::start_steps() {
    if (step_ >= steps_.size()) {
        awaiting_ = false;
        return;
    }
    start_cli(steps_[step_], 5000);
    awaiting_ = true;
}

void Connector::start_cleanup(Result result, const std::string &detail) {
    command_.cancel();
    if (!secure_config_file()) config_secure_ = false;
    wipe(psk_);
    cleanup_.clear();
    cleanup_idx_ = 0;
    awaiting_ = false;
    if (added_ && target_id_ >= 0) {
        cleanup_.push_back({"remove_network", std::to_string(target_id_)});
        cleanup_.push_back({"save_config"});
    }
    if (prev_id_ >= 0 && prev_id_ != target_id_) {
        cleanup_.push_back({"select_network", std::to_string(prev_id_)});
        cleanup_.push_back({"enable_network", std::to_string(prev_id_)});
    }
    cleanup_result_ = result;
    cleanup_detail_ = detail;
    phase_ = Phase::Cleanup;
    stage_ = "возвращаю прежнюю сеть…";
}

void Connector::finish(Result result, const std::string &detail) {
    mark_busy(false);
    wipe(pass_);
    wipe(psk_);
    awaiting_ = false;
    step_ = 0;
    wipe_steps(steps_);
    cleanup_.clear();
    phase_ = Phase::Done;
    if (result == Result::Connected)
        stage_ = "подключено";
    else if (result == Result::Cancelled)
        stage_ = "отменено";
    else
        stage_ = "ошибка";
    outcome_.done = true;
    outcome_.result = result;
    outcome_.detail = detail;
    outcome_.network_id = target_id_;
}

void Connector::fail(Result result, const std::string &detail) {
    if (added_ || selected_) start_cleanup(result, detail);
    else finish(result, detail);
}

void Connector::cancel(unsigned now_ms) {
    now_ = now_ms;
    if (!active()) return;
    if (phase_ == Phase::Cleanup || phase_ == Phase::CleanupOld) return;
    if (phase_ == Phase::Listing) {
        command_.cancel();
        finish(Result::Cancelled, "отменено");
        return;
    }
    // If add_network already finished but was not processed, remember its id
    // so the cleanup can remove it.
    if (phase_ == Phase::Adding && command_.finished() && ok_command()) {
        int id = first_int(command_.output());
        if (id >= 0) {
            target_id_ = id;
            added_ = true;
        }
    }
    start_cleanup(Result::Cancelled, "отменено");
}

void Connector::tick(unsigned now_ms) {
    now_ = now_ms;
    if (command_.running()) {
        bool done = command_.poll(now_);
        if (done && last_save_ && !secure_config_file())
            config_secure_ = false;
    }

    switch (phase_) {
    case Phase::Idle:
    case Phase::Done:
        return;

    case Phase::Listing: {
        if (!awaiting_ || !command_.finished()) return;
        awaiting_ = false;
        if (!ok_command()) {
            if (!ctrl_plain_) {
                ctrl_plain_ = true;
                start_cli({"list_networks"}, 4000);
                awaiting_ = true;
                return;
            }
            finish(Result::Unavailable,
                   "Wi-Fi выключен или supervisor недоступен");
            return;
        }
        saved_ = parse_list_networks(command_.output());
        prev_id_ = -1;
        for (const SavedNetwork &n : saved_)
            if (n.current) prev_id_ = n.id;

        plan_ = plan_connect(ssid_, security_, hidden_, !pass_.empty(), saved_);
        old_id_ = plan_.existing_id;
        if (plan_.action == Plan::Action::NoAction) {
            finish(Result::Unsupported, plan_.reason);
            return;
        }
        if (plan_.action == Plan::Action::SelectExisting) {
            target_id_ = plan_.existing_id;
            if (plan_.existing_current && pass_.empty()) {
                finish(Result::Connected, "уже подключено");
                return;
            }
            selected_ = true;
            wipe_steps(steps_);
            steps_ = {{"select_network", std::to_string(target_id_)},
                      {"enable_network", std::to_string(target_id_)}};
            step_ = 0;
            phase_ = Phase::Selecting;
            stage_ = "выбираю сеть…";
            start_steps();
            return;
        }
        if (plan_.need_psk && pass_.empty()) {
            finish(Result::ConfigError, "введите пароль");
            return;
        }
        phase_ = Phase::Adding;
        stage_ = "добавляю сеть…";
        start_add();
        return;
    }

    case Phase::Adding: {
        if (!awaiting_ || !command_.finished()) return;
        awaiting_ = false;
        if (!ok_command()) {
            fail(Result::ConfigError, "wpa_cli: add_network");
            return;
        }
        int id = first_int(command_.output());
        if (id < 0) {
            fail(Result::ConfigError, "wpa_cli: нет id новой сети");
            return;
        }
        target_id_ = id;
        added_ = true;
        if (security_ == Security::Open) {
            wipe(pass_);
            start_steps_config();
        } else if (is_psk_hex(pass_)) {
            psk_ = pass_;
            wipe(pass_);
            start_steps_config();
        } else {
            phase_ = Phase::Hashing;
            stage_ = "получаю PSK…";
            start_hash();
        }
        return;
    }

    case Phase::Hashing: {
        if (!awaiting_ || !command_.finished()) return;
        awaiting_ = false;
        bool ok = ok_command();
        int rc = command_.exit_code();
        bool timed_out = command_.timed_out();
        std::string out = command_.output();
        psk_ = hash_engine_ == 1 ? normalize_psk(out)
                                 : parse_wpa_passphrase(out);
        command_.clear();          // wipes the captured output

        if (ok && is_psk_hex(psk_)) {
            wipe(pass_);
            start_steps_config();
            return;
        }
        // python3 exists but failed (or printed garbage): try the argv
        // fallback once before giving up.
        if (hash_engine_ == 1 && !hash_fallback_tried_ &&
            !executable_path("wpa_passphrase").empty()) {
            start_hash_fallback();
            return;
        }
        std::string why = timed_out ? "таймаут" : ("rc=" + std::to_string(rc));
        std::string engine = hash_engine_ == 1 ? "python3" : "wpa_passphrase";
        wipe(pass_);
        fail(Result::ConfigError,
             "не удалось вычислить PSK (" + engine + ": " + why + ")");
        return;
    }

    case Phase::Configuring: {
        if (!awaiting_ || !command_.finished()) return;
        awaiting_ = false;
        if (!ok_command()) {
            fail(Result::ConfigError, "wpa_cli: set_network");
            return;
        }
        step_++;
        if (step_ < steps_.size()) {
            start_steps();
            return;
        }
        wipe(psk_);
        wipe_steps(steps_);
        steps_ = {{"select_network", std::to_string(target_id_)},
                  {"enable_network", std::to_string(target_id_)},
                  {"save_config"}};
        step_ = 0;
        selected_ = true;
        phase_ = Phase::Selecting;
        stage_ = "выбираю сеть…";
        start_steps();
        return;
    }

    case Phase::Selecting: {
        if (!awaiting_ || !command_.finished()) return;
        awaiting_ = false;
        bool is_save = !steps_[step_].empty() && steps_[step_][0] == "save_config";
        if (!ok_command() && !is_save) {
            fail(Result::ConfigError, "wpa_cli: select_network");
            return;
        }
        if (!ok_command() && is_save) save_failed_ = true;
        step_++;
        if (step_ < steps_.size()) {
            start_steps();
            return;
        }
        wait_from_ = now_;
        next_poll_ = now_;
        saw_handshake_ = false;
        saw_disconnect_ = false;
        phase_ = Phase::Waiting;
        stage_ = "подключаюсь…";
        return;
    }

    case Phase::Waiting: {
        if (awaiting_) {
            if (!command_.finished()) return;
            awaiting_ = false;
            WpaStatus st = parse_status(command_.output());
            last_state_ = st.wpa_state;
            if (st.wpa_state == "COMPLETED" &&
                (st.ssid.empty() || st.ssid == ssid_)) {
                if (added_ && old_id_ >= 0 && old_id_ != target_id_) {
                    cleanup_ = {{"remove_network", std::to_string(old_id_)},
                                {"save_config"}};
                    cleanup_idx_ = 0;
                    awaiting_ = false;
                    cleanup_result_ = Result::Connected;
                    cleanup_detail_ = connected_detail(save_failed_, config_secure_);
                    phase_ = Phase::CleanupOld;
                    stage_ = "убираю старую запись…";
                    return;
                }
                finish(Result::Connected,
                       connected_detail(save_failed_, config_secure_));
                return;
            }
            if (st.wpa_state.find("HANDSHAKE") != std::string::npos)
                saw_handshake_ = true;
            if (st.wpa_state == "DISCONNECTED" && now_ >= wait_from_ &&
                now_ - wait_from_ >= 5000)
                saw_disconnect_ = true;
            if (now_ >= wait_from_ && now_ - wait_from_ >= 30000) {
                if (saw_handshake_ || saw_disconnect_)
                    fail(Result::AuthFailed, "неверный пароль");
                else if (last_state_ == "SCANNING" || last_state_ == "INACTIVE")
                    fail(Result::NotFound, "сеть не найдена");
                else
                    fail(Result::Timeout, "не удалось подключиться (таймаут)");
                return;
            }
            next_poll_ = now_ + 1000;
            return;
        }
        if (now_ >= next_poll_) {
            start_cli({"status"}, 2000);
            awaiting_ = true;
        }
        return;
    }

    case Phase::CleanupOld:
    case Phase::Cleanup: {
        if (awaiting_) {
            if (!command_.finished()) return;
            awaiting_ = false;
            cleanup_idx_++;
        }
        if (cleanup_idx_ >= cleanup_.size()) {
            finish(cleanup_result_, cleanup_detail_);
            return;
        }
        start_cli(cleanup_[cleanup_idx_], 4000);
        awaiting_ = true;
        return;
    }
    }
}

void Connector::start_steps_config() {
    wipe_steps(steps_);
    std::string id = std::to_string(target_id_);
    steps_.push_back({"set_network", id, "ssid", quote_ssid(ssid_)});
    if (security_ == Security::Open)
        steps_.push_back({"set_network", id, "key_mgmt", "NONE"});
    else
        steps_.push_back({"set_network", id, "psk", psk_});
    if (hidden_)
        steps_.push_back({"set_network", id, "scan_ssid", "1"});
    step_ = 0;
    phase_ = Phase::Configuring;
    stage_ = "настраиваю…";
    start_steps();
}

void Connector::reset() {
    mark_busy(false);
    command_.clear();
    wipe(pass_);
    wipe(psk_);
    ssid_.clear();
    security_ = Security::Unknown;
    hidden_ = false;
    ctrl_plain_ = false;
    saved_.clear();
    plan_ = Plan();
    prev_id_ = -1;
    target_id_ = -1;
    old_id_ = -1;
    added_ = false;
    selected_ = false;
    save_failed_ = false;
    config_secure_ = true;
    last_save_ = false;
    hash_engine_ = 0;
    hash_fallback_tried_ = false;
    wipe_steps(steps_);
    step_ = 0;
    cleanup_.clear();
    cleanup_idx_ = 0;
    cleanup_result_ = Result::NoResult;
    cleanup_detail_.clear();
    wait_from_ = 0;
    next_poll_ = 0;
    saw_handshake_ = false;
    saw_disconnect_ = false;
    last_state_.clear();
    awaiting_ = false;
    stage_.clear();
    outcome_ = Outcome();
    phase_ = Phase::Idle;
}

void Connector::start_cli(const std::vector<std::string> &args,
                          unsigned timeout_ms) {
    last_save_ = !args.empty() && args[0] == "save_config";
    command_.start(cli_argv(args), timeout_ms, now_);
}

std::vector<std::string> Connector::cli_argv(
    const std::vector<std::string> &args) const {
    std::vector<std::string> v;
    v.push_back("wpa_cli");
    if (!ctrl_plain_) {
        v.push_back("-p");
        v.push_back(kCtrl);
    }
    v.push_back("-i");
    v.push_back(kIface);
    for (const std::string &a : args) v.push_back(a);
    return v;
}

bool Connector::ok_command() const {
    return !command_.timed_out() && command_.exit_code() == 0 &&
           !has_fail(command_.output());
}

} // namespace wificonnect
