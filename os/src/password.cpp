#include "password.h"

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace password {
namespace {

constexpr size_t kMinChars = 8;
constexpr size_t kMaxChars = 63;
constexpr const char *kDefaultPassword = "147147";
constexpr const char *kChpasswd = "/usr/bin/chpasswd";
constexpr const char *kDefaultMarker = "/etc/graphite-default-password";

bool has_control(const std::string &s) {
    for (unsigned char c : s)
        if (c < 0x20 || c == 0x7F) return true;
    return false;
}

} // namespace

size_t char_count(const std::string &utf8) {
    size_t n = 0;
    for (unsigned char c : utf8)
        if ((c & 0xC0) != 0x80) n++;
    return n;
}

Result validate(const std::string &pass, const std::string &repeat) {
    if (pass.empty()) return Result::Empty;
    if (has_control(pass) || has_control(repeat)) return Result::BadChar;
    // Before the length check: 147147 is six characters and would otherwise
    // be reported as "too short", hiding the real reason.
    if (pass == kDefaultPassword) return Result::IsDefault;
    size_t n = char_count(pass);
    if (n < kMinChars) return Result::TooShort;
    if (n > kMaxChars) return Result::TooLong;
    if (pass != repeat) return Result::Mismatch;
    return Result::Ok;
}

const char *error_text(Result r) {
    switch (r) {
    case Result::Ok: return "";
    case Result::Empty: return "Пароль не может быть пустым";
    case Result::TooShort: return "Короткий пароль: нужно от 8 символов";
    case Result::TooLong: return "Длинный пароль: не больше 63 символов";
    case Result::Mismatch: return "Пароли не совпадают";
    case Result::IsDefault: return "Это пароль по умолчанию, выберите другой";
    case Result::BadChar: return "Недопустимые символы: перевод строки и управляющие";
    }
    return "";
}

std::string chpasswd_line(const std::string &user, const std::string &pass) {
    if (user.empty() || pass.empty()) return std::string();
    if (user.find(':') != std::string::npos) return std::string();
    if (has_control(user) || has_control(pass)) return std::string();
    return user + ":" + pass + "\n";
}

void wipe(std::string &s) {
    if (s.empty()) return;
    volatile char *p = &s[0];
    for (size_t i = 0; i < s.size(); i++) p[i] = 0;
    s.clear();
}

const char *marker_path() {
    const char *e = std::getenv("GRAPHITE_DEFAULT_PASSWORD_MARKER");
    return (e && *e) ? e : kDefaultMarker;
}

bool default_active() { return access(marker_path(), F_OK) == 0; }

bool clear_marker() {
    if (unlink(marker_path()) == 0) return true;
    return errno == ENOENT;
}

// ------------------------------------------------------------------ changer

bool Changer::start(const std::string &user, const std::string &pass,
                    unsigned now_ms) {
    if (pid_ > 0) return false;
    reset();

    std::string line = chpasswd_line(user, pass);
    if (line.empty()) return false;

    int fds[2];
    if (pipe(fds) != 0) {
        wipe(line);
        return false;
    }
    pid_t pid = fork();
    if (pid < 0) {
        wipe(line);
        close(fds[0]);
        close(fds[1]);
        return false;
    }
    if (pid == 0) {
        close(fds[1]);
        if (dup2(fds[0], STDIN_FILENO) < 0) _exit(127);
        if (fds[0] > STDIN_FILENO) close(fds[0]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }
        char *const argv[] = {const_cast<char *>("chpasswd"), nullptr};
        execv(kChpasswd, argv);
        _exit(127);
    }

    close(fds[0]);
    // chpasswd can exit before reading (missing binary, no permission). Block
    // SIGPIPE around the write, or the shell would die together with the child.
    sigset_t block, old;
    sigemptyset(&block);
    sigaddset(&block, SIGPIPE);
    sigprocmask(SIG_BLOCK, &block, &old);
    size_t off = 0;
    while (off < line.size()) {
        ssize_t n = write(fds[1], line.data() + off, line.size() - off);
        if (n > 0) {
            off += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        break;
    }
    wipe(line);
    close(fds[1]);
    sigprocmask(SIG_SETMASK, &old, nullptr);

    pid_ = pid;
    started_ = now_ms ? now_ms : 1;
    rc_ = 0;
    done_ = false;
    timed_out_ = false;
    return true;
}

bool Changer::poll(unsigned now_ms) {
    if (pid_ <= 0) return false;
    int st = 0;
    pid_t r = waitpid(pid_, &st, WNOHANG);
    if (r == pid_) {
        rc_ = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
        pid_ = -1;
        done_ = true;
        return true;
    }
    if (r < 0 && errno == ECHILD) {
        // Someone else reaped it; report a failure instead of hanging.
        pid_ = -1;
        rc_ = -1;
        done_ = true;
        return true;
    }
    if (now_ms - started_ >= kTimeoutMs) {
        kill(pid_, SIGKILL);
        int st2 = 0;
        waitpid(pid_, &st2, 0);
        pid_ = -1;
        rc_ = -1;
        done_ = true;
        timed_out_ = true;
        return true;
    }
    return false;
}

void Changer::reset() {
    if (pid_ > 0) {
        kill(pid_, SIGKILL);
        int st = 0;
        waitpid(pid_, &st, 0);
    }
    pid_ = -1;
    started_ = 0;
    rc_ = 0;
    done_ = false;
    timed_out_ = false;
}

const char *Changer::detail() const {
    if (!done_) return "";
    if (timed_out_) return "chpasswd не ответил за 10 с";
    if (rc_ == 127) return "нет /usr/bin/chpasswd";
    if (rc_ != 0) return "chpasswd вернул ошибку";
    return "";
}

} // namespace password
