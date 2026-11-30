// Wi-Fi connect logic for the graphite shell (no X, no UI).
//
// The screen owns the widgets; this module owns everything that can be
// tested or must not depend on the UI: iwlist parsing/security
// classification, wpa_cli output parsing, SSID quoting, PSK checks, the
// connect plan, a fork/exec command runner with a timeout, and the
// asynchronous connect state machine.
//
// All wpa_cli calls use execvp() with an argv vector вЂ” no /bin/sh and no
// user data in a command string. The control socket is
// /run/wpa_supplicant_manual; a failed call is retried once on the default
// socket. Passwords are never logged, never written to settings, and are
// wiped after use.
#pragma once

#include <sys/types.h>
#include <string>
#include <utility>
#include <vector>

namespace wificonnect {

// ------------------------------------------------------------------ security

enum class Security {
    Open,
    WpaPsk,
    Wpa2Psk,
    Wpa3Sae,
    Owe,
    Wep,
    Enterprise,
    Unknown,
};

struct SecurityFlags {
    bool encrypted = false;
    bool wpa = false;          // WPA (v1) information element
    bool wpa2 = false;         // RSN / "IEEE 802.11i/WPA2" information element
    bool sae = false;          // authentication suite: SAE
    bool owe = false;          // authentication suite: OWE (Enhanced Open)
    bool psk = false;          // authentication suite: PSK
    bool eap = false;          // authentication suite: 802.1X / EAP
};

SecurityFlags flags_from_cell(const std::string &cell_text);
Security classify(const SecurityFlags &flags);
const char *security_label(Security s);     // short Russian/technical label
bool can_connect(Security s);               // false for SAE/OWE/WEP/enterprise

// --------------------------------------------------------------------- scan

struct ScanEntry {
    std::string ssid;
    int level = 0;
    bool has_level = false;
    Security security = Security::Unknown;
};

// Parse one `iwlist wlan0 scan` dump. Hidden cells (empty ESSID) are skipped,
// duplicates keep the strongest signal, entries are sorted by level and
// capped at max_entries.
std::vector<ScanEntry> parse_scan(const std::string &text, size_t max_entries = 7);

// ------------------------------------------------------------- wpa_cli text

struct SavedNetwork {
    int id = -1;
    std::string ssid;
    std::string bssid;
    std::string flags;
    bool current = false;
    bool disabled = false;
    bool temp_disabled = false;
};

std::vector<SavedNetwork> parse_list_networks(const std::string &text);

struct WpaStatus {
    std::string wpa_state;
    std::string ssid;
    std::string bssid;
};

WpaStatus parse_status(const std::string &text);

// ------------------------------------------------------------------ helpers

// `ssid` argument for `wpa_cli set_network <id> ssid ...`:
// returns a quoted token with " and \ escaped, control bytes replaced.
std::string quote_ssid(const std::string &ssid);

bool is_psk_hex(const std::string &s);      // exactly 64 hex characters
bool passphrase_ok(const std::string &s);   // 8..63 bytes or 64-hex PSK

// PSK (PBKDF2-SHA1) helper. On this device the stock `wpa_passphrase`
// without a password argument reads stdin via tcgetattr and fails on a
// pipe/file, so the primary path is python3 with the passphrase and SSID in
// the child environment (never in argv/cmdline):
//   python3 -c <script>   with GWPASS / GWSSID
std::string executable_path(const std::string &name);   // PATH lookup, "" if none
const char *psk_python_script();
std::vector<std::string> psk_python_argv(const std::string &python);
std::string normalize_psk(const std::string &out);      // trim, 64-hex or ""

// chmod 0600 on the wpa_supplicant config after save_config (the writer
// leaves it 0644). Returns false if the file exists but chmod failed; an
// absent file on the host is not an error.
bool secure_config_file();

// Extract psk=<64 hex> from `wpa_passphrase` output; empty when absent/invalid.
std::string parse_wpa_passphrase(const std::string &text);

void wipe(std::string &s);                  // overwrite the buffer, then clear

// -------------------------------------------------------------- plan / flow

struct Plan {
    enum class Action { NoAction, SelectExisting, AddNew };
    Action action = Action::NoAction;
    int existing_id = -1;
    bool existing_current = false;
    Security security = Security::Unknown;
    bool hidden = false;
    bool need_psk = false;
    std::string ssid;
    std::string reason;     // for Action::NoAction
};

// password_changed == false means "reuse the saved entry as is".
Plan plan_connect(const std::string &ssid, Security sec, bool hidden,
                  bool password_changed,
                  const std::vector<SavedNetwork> &saved);

// --------------------------------------------------------------- command

// One child process, argv only, stdout+stderr to a private /tmp file.
// start() returns immediately; poll(now_ms) must be called from the UI tick.
class Command {
public:
    using Env = std::vector<std::pair<std::string, std::string>>;

    Command() = default;
    Command(const Command &) = delete;
    Command &operator=(const Command &) = delete;
    ~Command();

    bool start(const std::vector<std::string> &argv, unsigned timeout_ms,
               unsigned now_ms, const std::string &stdin_data = std::string(),
               const Env &env = Env());
    bool running() const { return state_ == State::Running; }
    bool finished() const { return state_ == State::Done; }
    bool poll(unsigned now_ms);
    void cancel();
    void clear();

    int exit_code() const { return rc_; }
    bool timed_out() const { return timed_out_; }
    const std::string &output() const { return output_; }

private:
    enum class State { Idle, Running, Done };
    void finish(int rc, bool timeout);
    State state_ = State::Idle;
    pid_t pid_ = -1;
    unsigned started_ = 0;
    unsigned timeout_ = 0;
    int rc_ = 0;
    bool timed_out_ = false;
    std::string out_path_;
    std::string output_;
};

// ------------------------------------------------------------- connector

// Asynchronous connect: list saved networks, add/select one, configure it,
// wait for COMPLETED, and on failure/cancel restore the previously selected
// network. The UI calls begin(), tick(now) and optionally cancel(now).
class Connector {
public:
    enum class Result {
        NoResult,
        Connected,
        AuthFailed,
        NotFound,
        Timeout,
        Unavailable,
        Unsupported,
        Cancelled,
        ConfigError,
    };

    struct Outcome {
        bool done = false;
        Result result = Result::NoResult;
        std::string detail;
        int network_id = -1;
    };

    Connector() = default;
    Connector(const Connector &) = delete;
    Connector &operator=(const Connector &) = delete;
    ~Connector();

    // Returns false when another connection is already in progress.
    bool begin(const std::string &ssid, Security sec, bool hidden,
               const std::string &passphrase, unsigned now_ms);
    void tick(unsigned now_ms);
    void cancel(unsigned now_ms);
    void reset();

    bool active() const {
        return phase_ != Phase::Idle && phase_ != Phase::Done;
    }
    const std::string &stage() const { return stage_; }
    const Outcome &outcome() const { return outcome_; }
    int network_id() const { return target_id_; }

private:
    enum class Phase {
        Idle,
        Listing,
        Adding,
        Hashing,
        Configuring,
        Selecting,
        Waiting,
        CleanupOld,
        Cleanup,
        Done,
    };

    void start_list();
    void start_add();
    void start_hash();
    void start_hash_fallback();
    void start_steps();
    void start_steps_config();
    void start_cleanup(Result result, const std::string &detail);
    void finish(Result result, const std::string &detail);
    void fail(Result result, const std::string &detail);
    void start_cli(const std::vector<std::string> &args, unsigned timeout_ms);
    std::vector<std::string> cli_argv(const std::vector<std::string> &args) const;
    bool ok_command() const;

    Phase phase_ = Phase::Idle;
    Command command_;
    bool awaiting_ = false;
    unsigned now_ = 0;

    std::string ssid_;
    std::string pass_;
    std::string psk_;
    Security security_ = Security::Unknown;
    bool hidden_ = false;
    bool ctrl_plain_ = false;

    std::vector<SavedNetwork> saved_;
    Plan plan_;
    int prev_id_ = -1;
    int target_id_ = -1;
    int old_id_ = -1;
    bool added_ = false;
    bool selected_ = false;
    bool save_failed_ = false;
    bool config_secure_ = true;
    bool last_save_ = false;
    int hash_engine_ = 0;          // 1 = python3, 2 = wpa_passphrase fallback
    bool hash_fallback_tried_ = false;

    std::vector<std::vector<std::string>> steps_;
    size_t step_ = 0;

    std::vector<std::vector<std::string>> cleanup_;
    size_t cleanup_idx_ = 0;
    Result cleanup_result_ = Result::NoResult;
    std::string cleanup_detail_;

    unsigned wait_from_ = 0;
    unsigned next_poll_ = 0;
    bool saw_handshake_ = false;
    bool saw_disconnect_ = false;
    std::string last_state_;

    std::string stage_;
    Outcome outcome_;
};

} // namespace wificonnect
