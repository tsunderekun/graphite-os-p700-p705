#include "desktop.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <set>
#include <utility>
#include <unistd.h>

namespace {

std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string lower(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}

// Whole-file read; .desktop files are small, the cap only stops a runaway file.
std::string read_file(const std::string &path) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return "";
    std::string out;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) {
        out.append(buf, n);
        if (out.size() > 256 * 1024) break;
    }
    std::fclose(f);
    return out;
}

// Directories are read from the file system: sort for a stable catalog order
// regardless of readdir() order.
std::vector<std::string> desktop_files(const std::string &dir) {
    std::vector<std::string> out;
    DIR *d = opendir(dir.c_str());
    if (!d) return out;
    struct dirent *e;
    while ((e = readdir(d)) != nullptr) {
        std::string n = e->d_name;
        if (n.size() <= 8 || n.compare(n.size() - 8, 8, ".desktop") != 0) continue;
        out.push_back(n);
    }
    closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

bool has_file_code(const std::string &raw) {
    for (size_t i = 0; i + 1 < raw.size(); i++) {
        if (raw[i] != '%') continue;
        char c = raw[i + 1];
        if (c == 'f' || c == 'F' || c == 'u' || c == 'U') return true;
        if (c == '%') i++;   // "%%" is a literal percent, not a code
    }
    return false;
}

bool needs_quote(const std::string &s) {
    for (char c : s) {
        if (c == ' ' || c == '\t' || c == '"' || c == '\'' || c == '\\' ||
            c == '$' || c == '`' || c == '&' || c == '|' || c == ';' ||
            c == '<' || c == '>' || c == '(' || c == ')' || c == '*' ||
            c == '?' || c == '[' || c == ']' || c == '#' || c == '~' ||
            c == '!' || c == '{' || c == '}' || c == '\r' || c == '\n')
            return true;
    }
    return false;
}

std::string quote_arg(const std::string &s) {
    if (s.empty()) return "\"\"";
    if (!needs_quote(s)) return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\' || c == '$' || c == '`') out += '\\';
        out += c;
    }
    out += '"';
    return out;
}

// One Exec token: content with quotes already stripped, plus the codes it had.
struct ExecTok {
    std::string text;
    bool had_code = false;
};

} // namespace

namespace desktop {

bool valid_file_path(const std::string &path) {
    if (path.empty() || path.size() > 4096) return false;
    for (unsigned char c : path)
        if (c == 0 || c == '\r' || c == '\n') return false;
    return true;
}

bool tokenize_exec(const std::string &raw, bool terminal,
                   std::vector<std::string> &out, const std::string &path) {
    out.clear();
    if (raw.empty() || raw.size() > 8192 || (!path.empty() && !valid_file_path(path)))
        return false;
    std::vector<ExecTok> toks;
    ExecTok cur;
    bool has = false, in_quote = false, used_path = false;
    bool saw_file_code = false;

    auto flush = [&]() -> bool {
        if (has) {
            if (cur.text.empty() && !cur.had_code) return false;
            toks.push_back(cur);
        }
        cur = ExecTok();
        has = false;
        return true;
    };

    for (size_t i = 0; i < raw.size(); i++) {
        const char c = raw[i];
        if (c == '\r' || c == '\n' ||
            ((unsigned char)c < 0x20 && c != '\t'))
            return false;
        if (c == '"') {
            in_quote = !in_quote;
            // A field code is already a complete argv token. Its closing
            // quote must not manufacture a second empty token (Exec="%f").
            if (!(cur.had_code && cur.text.empty() && has && !in_quote))
                has = true;
            continue;
        }
        if (c == '\\' && i + 1 < raw.size()) {
            const char n = raw[i + 1];
            // Inside quotes a backslash only escapes the shell-ish set; outside
            // it escapes the next character as-is.
            if (!in_quote || n == '"' || n == '\\' || n == '`' || n == '$') {
                cur.text += n;
                i++;
            } else {
                cur.text += c;
            }
            has = true;
            continue;
        }
        if (!in_quote && (c == ' ' || c == '\t')) {
            if (!flush()) return false;
            continue;
        }
        if (c == '%' && i + 1 < raw.size()) {
            const char n = raw[i + 1];
            if (n == '%') {
                cur.text += '%';
                has = true;
                i++;
                continue;
            }
            if (n == 'f' || n == 'F' || n == 'u' || n == 'U') {
                // A field code must be its own argv element. In particular,
                // do not turn --file=%f into an option carrying untrusted text.
                if (has && !cur.text.empty()) {
                    if (!flush()) return false;
                }
                cur.had_code = true;
                saw_file_code = true;
                has = true;
                i++;
                continue;
            }
            if (n == 'i' || n == 'c' || n == 'k') {
                if (cur.had_code) return false;
                cur.had_code = true;
                has = true;
                i++;
                continue;
            }
            return false;       // unknown field codes are not executable data
        }
        if (cur.had_code) return false;
        cur.text += c;
        has = true;
    }
    if (in_quote || !flush() || toks.empty()) return false;

    for (const ExecTok &t : toks) {
        if (t.had_code) {
            if (!path.empty() && !used_path) {
                out.push_back("--");
                out.push_back(path);
                used_path = true;
            }
        } else {
            out.push_back(t.text);
        }
    }
    // File arguments are always a separate positional argument. This is
    // deliberately conservative: it works for the catalog's known programs
    // and prevents a path beginning with '-' from becoming an option.
    if (!path.empty() && !used_path) {
        out.push_back("--");
        out.push_back(path);
    } else if (saw_file_code && path.empty()) {
        // A launcher without a file is valid for an application entry; field
        // codes simply disappear as required by the desktop-entry contract.
    }
    if (out.empty() || out[0].empty()) return false;
    if (terminal) out.insert(out.begin(), {"xterm", "-e"});
    return out.size() <= 64;
}

std::string clean_exec(const std::string &raw, bool terminal,
                       const std::string &path) {
    std::vector<std::string> argv;
    if (!tokenize_exec(raw, terminal, argv, path)) return "";
    std::string out;
    for (const std::string &arg : argv) {
        if (!out.empty()) out += ' ';
        out += quote_arg(arg);
    }
    return out;
}

bool command_argv(const DesktopApp &app, const std::string &path,
                  std::vector<std::string> &out) {
    return tokenize_exec(app.exec_raw, app.terminal, out, path);
}

std::string command_line(const DesktopApp &app, const std::string &path) {
    std::vector<std::string> argv;
    if (!command_argv(app, path, argv)) return "";
    std::string out;
    for (const std::string &arg : argv) {
        if (!out.empty()) out += ' ';
        out += quote_arg(arg);
    }
    return out;
}

namespace {

bool safe_component(const std::string &path, bool final) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return false;
    if (st.st_uid != 0 || (st.st_mode & 022) != 0) return false;
    return final ? S_ISREG(st.st_mode) : S_ISDIR(st.st_mode);
}

bool trusted_path(const std::string &path) {
    if (path.empty() || path[0] != '/') return false;
    size_t pos = 1;
    while (pos <= path.size()) {
        size_t slash = path.find('/', pos);
        std::string part = path.substr(0, slash == std::string::npos ? path.size() : slash);
        if (!safe_component(part, slash == std::string::npos)) return false;
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    return true;
}

bool allowed_program(const std::string &prog) {
    size_t slash = prog.find_last_of('/');
    if (slash != std::string::npos &&
        prog.compare(0, 9, "/usr/bin/") != 0 &&
        prog.compare(0, 15, "/usr/local/bin/") != 0)
        return false;
    const std::string base = slash == std::string::npos ? prog : prog.substr(slash + 1);
    static const char *const k[] = {
        "dillo", "netsurf", "netsurf-gtk3", "pcmanfm", "thunar",
        "mousepad", "leafpad", "gedit", "geany", "mupdf", "xpdf",
        "evince", "gpicview", "eog", "feh", "xterm", "uxterm",
        "st", "urxvt", "htop", "vim", "nvim", "yad", "zenity",
        "xmessage", "xarchiver", "file-roller", "engrampa", "galculator"
    };
    for (const char *name : k) if (base == name) return true;
    return false;
}

bool resolve_executable_impl(const std::string &program, std::string &absolute) {
    if (!allowed_program(program)) return false;
    std::vector<std::string> candidates;
    if (program.find('/') != std::string::npos) {
        candidates.push_back(program);
    } else {
        candidates.push_back("/usr/local/bin/" + program);
        candidates.push_back("/usr/bin/" + program);
        candidates.push_back("/bin/" + program);
    }
    for (const std::string &candidate : candidates) {
        struct stat st;
        if (stat(candidate.c_str(), &st) == 0 && S_ISREG(st.st_mode) &&
            st.st_uid == 0 && (st.st_mode & 022) == 0 && access(candidate.c_str(), X_OK) == 0) {
            absolute = candidate;
            return true;
        }
    }
    return false;
}

} // namespace

bool resolve_executable(const std::string &program, std::string &absolute) {
    return resolve_executable_impl(program, absolute);
}

bool launch_allowed(const DesktopApp &app) {
    std::vector<std::string> argv;
    if (!trusted_path(app.path) || !command_argv(app, "", argv) || argv.empty()) return false;
    size_t first = argv[0] == "xterm" && argv.size() > 2 ? 2 : 0;
    std::string resolved;
    return first < argv.size() && resolve_executable_impl(argv[first], resolved);
}

bool parse(const std::string &id, const std::string &text, DesktopApp &out) {
    out = DesktopApp();
    out.id = id;

    bool saw_group = false, in_entry = false;
    std::string type, name, name_ru, name_ru_alt, exec_raw, icon, mime_raw;
    bool terminal = false, nodisplay = false, hidden = false;
    int ru_rank = 0;          // 2 = Name[ru], 1 = another ru variant
    bool have_type = false, have_name = false, have_exec = false;
    bool have_icon = false, have_mime = false;

    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();

        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '[') {
            std::string group = trim(line);
            in_entry = (group == "[Desktop Entry]");
            saw_group = saw_group || in_entry;
            continue;
        }
        if (!in_entry) continue;   // [Desktop Action ...] keys are not ours

        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        const std::string val = trim(line.substr(eq + 1));

        if (key == "Type") {
            if (!have_type) type = val;
            have_type = true;
        } else if (key == "Name") {
            if (!have_name) name = val;
            have_name = true;
        } else if (key == "Name[ru]") {
            if (ru_rank < 2) name_ru = val;
            ru_rank = 2;
        } else if (key.compare(0, 7, "Name[ru") == 0) {
            if (ru_rank < 1) { name_ru_alt = val; ru_rank = 1; }
        } else if (key == "Exec") {
            if (!have_exec) exec_raw = val;
            have_exec = true;
        } else if (key == "Icon") {
            if (!have_icon) icon = val;
            have_icon = true;
        } else if (key == "Terminal") {
            terminal = (val == "true");
        } else if (key == "NoDisplay") {
            nodisplay = (val == "true");
        } else if (key == "Hidden") {
            hidden = (val == "true");
        } else if (key == "MimeType") {
            if (!have_mime) mime_raw = val;
            have_mime = true;
        }
    }

    if (!saw_group) return false;
    if (have_type && type != "Application") return false;
    // Name[ru] wins over Name by design; Name[ru_RU] and friends are fallbacks.
    const std::string display = !name_ru.empty() ? name_ru
                              : !name_ru_alt.empty() ? name_ru_alt
                                                     : name;
    if (display.empty() || exec_raw.empty()) return false;

    out.exec_raw = exec_raw;
    out.exec = clean_exec(exec_raw, terminal);
    if (out.exec.empty() || out.exec == "xterm -e ") return false;
    out.name = display;
    out.icon = icon;
    out.terminal = terminal;
    out.nodisplay = nodisplay;
    out.hidden = hidden;
    out.takes_file = has_file_code(exec_raw);

    size_t p = 0;
    while (p <= mime_raw.size()) {
        size_t semi = mime_raw.find(';', p);
        if (semi == std::string::npos) semi = mime_raw.size();
        std::string m = trim(mime_raw.substr(p, semi - p));
        p = semi + 1;
        if (!m.empty()) out.mimes.push_back(m);
    }
    return true;
}

bool mime_match(const std::string &pattern, const std::string &mime) {
    if (pattern == mime) return true;
    if (pattern == "*/*") return true;
    size_t slash = mime.find('/');
    if (slash == std::string::npos) return false;
    return pattern == mime.substr(0, slash) + "/*";
}

void Catalog::set_dirs(const std::vector<std::string> &dirs) {
    dirs_ = dirs;
    loaded_ = false;
    apps_.clear();
    sig_ = 0;
}

void Catalog::add_dir(const std::string &dir) {
    dirs_.push_back(dir);
    loaded_ = false;
}

unsigned long long Catalog::signature() const {
    unsigned long long h = 1469598103934665603ULL;
    auto mix = [&h](const std::string &s) {
        for (unsigned char c : s) {
            h ^= c;
            h *= 1099511628211ULL;
        }
    };
    for (const std::string &dir : dirs_) {
        mix(dir);
        struct stat ds;
        if (stat(dir.c_str(), &ds) != 0) {
            mix("missing");
            continue;
        }
        char b[64];
        std::snprintf(b, sizeof b, "|%lld|%lld", (long long)ds.st_mtime,
                      (long long)ds.st_ino);
        mix(b);
        for (const std::string &n : desktop_files(dir)) {
            struct stat fs;
            std::string full = dir + "/" + n;
            if (stat(full.c_str(), &fs) != 0) {
                mix(n + "?");
                continue;
            }
            std::snprintf(b, sizeof b, "|%lld|%lld", (long long)fs.st_mtime,
                          (long long)fs.st_size);
            mix(n);
            mix(b);
        }
    }
    return h;
}

bool Catalog::refresh(bool force) {
    const unsigned long long sig = signature();
    if (!force && loaded_ && sig == sig_) return false;

    std::vector<DesktopApp> vis;
    std::set<std::string> seen;
    for (const std::string &dir : dirs_) {
        for (const std::string &n : desktop_files(dir)) {
            // Earlier dirs (user/local) shadow later ones with the same id.
            if (!seen.insert(n).second) continue;
            DesktopApp a;
            if (!desktop::parse(n, read_file(dir + "/" + n), a)) continue;
            if (a.nodisplay || a.hidden) continue;
            a.path = dir + "/" + n;
            vis.push_back(std::move(a));
        }
    }
    std::stable_sort(vis.begin(), vis.end(),
                     [](const DesktopApp &a, const DesktopApp &b) {
                         const std::string la = lower(a.name), lb = lower(b.name);
                         if (la != lb) return la < lb;
                         return a.id < b.id;
                     });
    apps_ = std::move(vis);
    sig_ = sig;
    loaded_ = true;
    generation_++;
    return true;
}

const DesktopApp *Catalog::find(const std::string &id) const {
    for (const DesktopApp &a : apps_)
        if (a.id == id) return &a;
    return nullptr;
}

std::vector<const DesktopApp *> Catalog::handlers(const std::string &mime) const {
    std::vector<std::pair<int, const DesktopApp *>> hits;
    for (const DesktopApp &a : apps_) {
        int best = 99;
        for (const std::string &p : a.mimes) {
            int rank = -1;
            if (p == mime) rank = 0;
            else if (p == "*/*") rank = 2;
            else {
                size_t slash = mime.find('/');
                if (slash != std::string::npos &&
                    p == mime.substr(0, slash) + "/*")
                    rank = 1;
            }
            if (rank >= 0 && rank < best) best = rank;
        }
        if (best < 99) hits.push_back(std::make_pair(best, &a));
    }
    std::stable_sort(hits.begin(), hits.end(),
                     [](const std::pair<int, const DesktopApp *> &a,
                        const std::pair<int, const DesktopApp *> &b) {
                         return a.first < b.first;
                     });
    std::vector<const DesktopApp *> out;
    out.reserve(hits.size());
    for (const auto &h : hits) out.push_back(h.second);
    return out;
}

std::vector<std::string> Catalog::mime_types() const {
    std::set<std::string> uniq;
    for (const DesktopApp &a : apps_)
        for (const std::string &p : a.mimes) uniq.insert(p);
    return std::vector<std::string>(uniq.begin(), uniq.end());
}

Catalog &catalog() {
    static Catalog c = [] {
        Catalog out;
        // XDG order: local overrides system.
        out.set_dirs({"/usr/local/share/applications", "/usr/share/applications"});
        return out;
    }();
    return c;
}

} // namespace desktop
