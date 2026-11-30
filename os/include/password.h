// User password change for the graphite shell (no X, no UI).
//
// The screen owns the dialog; this module owns everything that must be
// testable or must not leak: validation, the exact chpasswd stdin line,
// buffer wiping, the default-password marker and a fork/exec runner.
//
// The password never appears in argv, in a command string, in a temporary
// file, in settings or in a log. It goes through a pipe into chpasswd's
// stdin, and that child is the only consumer.
#pragma once

#include <sys/types.h>
#include <string>

namespace password {

// ---------------------------------------------------------------- validation

enum class Result {
    Ok,
    Empty,
    TooShort,
    TooLong,
    Mismatch,
    IsDefault,
    BadChar,
};

// Length is counted in UTF-8 characters (not bytes), 8..63. Spaces and
// non-ASCII letters are allowed; control bytes (including \n and \r, which
// chpasswd would read as a line break) and the default 147147 are not.
Result validate(const std::string &pass, const std::string &repeat);
const char *error_text(Result r);        // ready-to-show Russian text, "" for Ok
size_t char_count(const std::string &utf8);

// ---------------------------------------------------------------- chpasswd

// "user:<password>\n" — exactly what chpasswd reads from stdin. Returns an
// empty string when the pair cannot be represented on one line (empty or
// colon in the user name, control bytes in the password).
std::string chpasswd_line(const std::string &user, const std::string &pass);

// Overwrite the string bytes, then clear it. Cleared strings normally keep
// their heap buffer, so the bytes would otherwise survive until reuse.
void wipe(std::string &s);

// ------------------------------------------------------------- default marker

// GRAPHITE_DEFAULT_PASSWORD_MARKER (host preview) or
// /etc/graphite-default-password: the file exists while the `user` password
// is still the shipped default.
const char *marker_path();
bool default_active();
bool clear_marker();                     // true when the marker is gone

// --------------------------------------------------------------- async run

// fork + execv("/usr/bin/chpasswd") with the line on stdin; 10 s timeout.
// start() returns at once and wipes the line before returning; poll() is
// called from the screen tick. The password itself is never stored here.
class Changer {
public:
    static constexpr unsigned kTimeoutMs = 10000;

    Changer() = default;
    Changer(const Changer &) = delete;
    Changer &operator=(const Changer &) = delete;
    ~Changer() { reset(); }

    bool start(const std::string &user, const std::string &pass,
               unsigned now_ms);
    bool running() const { return pid_ > 0; }
    // True exactly once, when the child exited or was killed on timeout.
    bool poll(unsigned now_ms);
    void reset();

    bool finished() const { return done_; }
    bool ok() const { return done_ && !timed_out_ && rc_ == 0; }
    bool timed_out() const { return timed_out_; }
    int exit_code() const { return rc_; }  // -1: killed / signal / unknown
    const char *detail() const;            // short Russian reason, "" on ok

private:
    pid_t pid_ = -1;
    unsigned started_ = 0;
    int rc_ = 0;
    bool done_ = false;
    bool timed_out_ = false;
};

} // namespace password
