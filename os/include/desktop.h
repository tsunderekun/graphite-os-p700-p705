// Freedesktop .desktop parsing and the MIME -> handler index.
// STL/POSIX only: no X11, no graphite.h, so tools/desktop_test.cpp can build
// and run it on any host. The launcher (screens/apps.cpp) and the settings
// catalog (screens/set_apps.cpp) share one cached instance, desktop::catalog().
#pragma once

#include <string>
#include <vector>

// One [Desktop Entry] group that describes a launchable application.
// Empty/absent keys stay empty; booleans default to false.
struct DesktopApp {
    std::string id;        // file name, e.g. "dillo.desktop"
    std::string name;      // Name[ru] when present, else Name
    std::string exec;      // display-only argv rendering; never passed to a shell
    std::string exec_raw;  // Exec= as found in the file, for re-cleaning with a path
    std::string icon;      // Icon=, may be empty
    std::string path;      // absolute path of the .desktop file
    bool terminal = false; // Terminal=true
    bool nodisplay = false;// NoDisplay=true
    bool hidden = false;   // Hidden=true
    bool takes_file = false; // Exec had %f/%F/%u/%U: the app opens files or URLs
    std::vector<std::string> mimes; // MimeType= split on ';'
};

namespace desktop {

// Parse one .desktop file body. Returns false when the text is not a launchable
// Application entry: no [Desktop Entry] group, Type other than Application,
// empty Name/Exec, or only a [Desktop Action ...] group with keys.
// NoDisplay/Hidden entries parse fine (flags are set) and are filtered by the
// Catalog, so callers can still count or explain them.
bool parse(const std::string &id, const std::string &text, DesktopApp &out);

// Parse Exec= into argv. Quoting and escaping are handled as desktop-entry
// syntax, never as shell syntax. File/URL field codes are represented by one
// final "--", path argv pair when path is supplied; %i/%c/%k disappear and
// %% is a literal percent. Terminal=true prefixes {"xterm", "-e"}.
bool tokenize_exec(const std::string &raw, bool terminal,
                   std::vector<std::string> &out,
                   const std::string &path = "");

// Display-only compatibility helper. The returned text is not executable.
std::string clean_exec(const std::string &raw, bool terminal,
                       const std::string &path = "");

// Build argv for an already parsed entry, optionally opening path.
bool command_argv(const DesktopApp &app, const std::string &path,
                  std::vector<std::string> &out);

// Display-only compatibility helper; callers that launch must use
// command_argv() and apphost_launch_argv().
std::string command_line(const DesktopApp &app, const std::string &path = "");

// File arguments are rejected at the external-launch boundary when they carry
// NUL/CR/LF. NUL cannot occur in a POSIX pathname, but checking std::string
// here also makes host tests and future callers fail closed.
bool valid_file_path(const std::string &path);

// Launch policy for catalog entries: root-owned, non-user-writable desktop
// file and parents, plus a small known executable allowlist. This is a launch
// gate, not a claim that the application or its input is sandboxed.
bool launch_allowed(const DesktopApp &app);

// Resolve a permitted program through fixed system directories and verify its
// owner/mode. Relative Exec names are never left to an inherited PATH.
bool resolve_executable(const std::string &program, std::string &absolute);

// Freedesktop MIME matching: exact, then "type/*", then "*/*".
bool mime_match(const std::string &pattern, const std::string &mime);

// A directory scan with an in-memory cache. refresh() re-reads only when the
// on-disk signature (directory mtime plus every *.desktop name/mtime/size)
// changed, so calling it from draw() is cheap; generation() bumps on reload.
class Catalog {
public:
    void set_dirs(const std::vector<std::string> &dirs);
    void add_dir(const std::string &dir);          // first added wins on id clash
    const std::vector<std::string> &dirs() const { return dirs_; }

    bool refresh(bool force = false);              // true when it re-read
    unsigned generation() const { return generation_; }

    // Visible applications only: Type=Application, parseable, not
    // NoDisplay/Hidden, sorted by lower(name) then id.
    const std::vector<DesktopApp> &apps() const { return apps_; }

    const DesktopApp *find(const std::string &id) const;

    // Apps that declare mime, exact patterns first, then type/*, then */*.
    std::vector<const DesktopApp *> handlers(const std::string &mime) const;

    // Every pattern declared by the visible apps, sorted and unique.
    std::vector<std::string> mime_types() const;

private:
    unsigned long long signature() const;
    std::vector<std::string> dirs_;
    std::vector<DesktopApp> apps_;
    unsigned long long sig_ = 0;
    unsigned generation_ = 0;
    bool loaded_ = false;
};

// Shared instance: /usr/local/share/applications (higher priority, as XDG
// orders it) then /usr/share/applications.
Catalog &catalog();

} // namespace desktop
