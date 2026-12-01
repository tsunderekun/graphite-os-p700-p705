// Parser/catalog tests for the .desktop module (src/desktop.cpp).
// Host-only, no X11: g++ -std=c++17 -Iinclude tools/desktop_test.cpp src/desktop.cpp
// Run from os/: ./build/desktop_test tools/fixtures/desktop tools/fixtures/desktop_local
#include "desktop.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

int g_fail = 0;

void check(bool ok, const std::string &what, const std::string &got = "") {
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s", what.c_str());
    if (!got.empty()) std::fprintf(stderr, "  [got: %s]", got.c_str());
    std::fprintf(stderr, "\n");
    g_fail++;
}

void eq(const std::string &got, const std::string &want, const std::string &what) {
    check(got == want, what, got);
}

std::string read_file(const std::string &path) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return "";
    std::string out;
    char buf[1024];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    std::fclose(f);
    return out;
}

bool put(const std::string &path, const std::string &text) {
    FILE *f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    std::fclose(f);
    return ok;
}

std::string ids(const std::vector<const DesktopApp *> &v) {
    std::string out;
    for (const DesktopApp *a : v) {
        if (!out.empty()) out += ",";
        out += a->id;
    }
    return out;
}

// One file that is parsed straight from a string, no fixtures involved.
bool parse_text(const std::string &text, DesktopApp &out) {
    return desktop::parse("inline.desktop", text, out);
}

} // namespace

int main(int argc, char **argv) {
    const std::string root = argc > 1 ? argv[1] : "tools/fixtures/desktop";
    const std::string local = argc > 2 ? argv[2] : "tools/fixtures/desktop_local";

    // ---------------------------------------------------------- clean_exec
    eq(desktop::clean_exec("dillo %u", false), "dillo", "drop %u");
    eq(desktop::clean_exec("mousepad %F", false), "mousepad", "drop %F");
    eq(desktop::clean_exec("xarchiver %f %i %c %k", false), "xarchiver",
       "drop %f %i %c %k");
    eq(desktop::clean_exec("htop", true), "xterm -e htop", "Terminal=true prefix");
    eq(desktop::clean_exec("\"/opt/My App/start.sh\" --title=\"My App\" %i",
                           false),
       "\"/opt/My App/start.sh\" \"--title=My App\"",
       "quotes stripped, quoted args kept");
    eq(desktop::clean_exec("app 100%% %k", false), "app 100%", "%% literal");
    eq(desktop::clean_exec("mupdf %f", false, "/media/sd/Книга 1.pdf"),
       "mupdf -- \"/media/sd/Книга 1.pdf\"", "path is a separate argv");
    eq(desktop::clean_exec("dillo %u", false, "http://example.com/a b"),
        "dillo -- \"http://example.com/a b\"", "url is a separate argv");
    eq(desktop::clean_exec("realapp %U", false, "file.txt"), "realapp -- file.txt",
       "single file code consumed once");
    eq(desktop::clean_exec("app %z", false), "", "unknown code rejected");
    eq(desktop::clean_exec("", false), "", "empty exec");

    std::vector<std::string> av;
    check(desktop::tokenize_exec("mousepad \"a b; $()\"", false, av),
          "metacharacters stay argv data");
    check(av.size() == 2 && av[1] == "a b; $()", "metacharacters are one argv");
    check(desktop::tokenize_exec("htop", true, av), "terminal argv");
    check(av.size() == 3 && av[0] == "xterm" && av[1] == "-e" && av[2] == "htop",
          "terminal prefixes argv without shell");
    check(desktop::tokenize_exec("mousepad %f", false, av, "/tmp/a file;name.txt"),
          "file argv");
    check(av.size() == 3 && av[1] == "--" && av[2] == "/tmp/a file;name.txt",
          "file is separate after --");
    check(!desktop::tokenize_exec("echo bad\nnext", false, av), "Exec newline rejected");
    check(desktop::tokenize_exec("echo $(touch /tmp/pwn)", false, av) &&
          av.size() == 3 && av[1] == "$(touch" && av[2] == "/tmp/pwn)",
          "shell syntax is data, not execution");
    check(!desktop::valid_file_path("/tmp/a\nfile"), "CR/LF path rejected");
    check(desktop::valid_file_path("/tmp/-a-b file;name"), "dash and semicolon path allowed");
    check(desktop::tokenize_exec("mupdf %f", false, av, "/tmp/-a-b file;name") &&
          av.size() == 3 && av[1] == "--" && av[2] == "/tmp/-a-b file;name",
          "leading dash remains after --");

    // ---------------------------------------------------------- parse fields
    DesktopApp d;
    check(desktop::parse("dillo.desktop", read_file(root + "/dillo.desktop"), d),
          "dillo parses");
    eq(d.name, "Дилло", "Name[ru] wins");
    eq(d.exec, "dillo", "dillo exec");
    eq(d.icon, "dillo", "dillo icon");
    check(d.takes_file, "dillo takes a file/url");
    check(!d.terminal, "dillo is not Terminal");
    check(d.mimes.size() == 3, "dillo has 3 mime types");
    eq(d.mimes.empty() ? "" : d.mimes[0], "text/html", "first mime");

    DesktopApp m;
    check(desktop::parse("mousepad.desktop", read_file(root + "/mousepad.desktop"), m),
          "mousepad parses");
    eq(m.name, "Текстовый редактор", "Name[ru] over Name");
    eq(m.exec, "mousepad", "mousepad exec");

    DesktopApp h;
    check(desktop::parse("htop.desktop", read_file(root + "/htop.desktop"), h),
          "htop parses");
    check(h.terminal, "Terminal flag");
    eq(h.exec, "xterm -e htop", "Terminal exec wrapped");

    DesktopApp q;
    check(desktop::parse("quoted.desktop", read_file(root + "/quoted.desktop"), q),
          "quoted parses");
    eq(q.exec, "\"/opt/My App/start.sh\" --file= \"--title=My App\"",
       "quoted exec cleaned");

    DesktopApp a;
    check(desktop::parse("action.desktop", read_file(root + "/action.desktop"), a),
          "action parses");
    eq(a.name, "Real Name", "only [Desktop Entry] keys are used");
    eq(a.exec, "realapp", "action Exec is ignored");

    DesktopApp o;
    check(desktop::parse("old_ru.desktop", read_file(root + "/old_ru.desktop"), o),
          "old_ru parses");
    eq(o.name, "Старое", "Name[ru_RU] fallback");

    DesktopApp hidden;
    check(desktop::parse("panel.desktop", read_file(root + "/panel.desktop"), hidden),
          "NoDisplay entry still parses");
    check(hidden.nodisplay, "NoDisplay flag");

    check(!desktop::parse("broken.desktop", read_file(root + "/broken.desktop"), hidden),
          "broken file rejected");
    check(!desktop::parse("link.desktop", read_file(root + "/link.desktop"), hidden),
          "Type=Link rejected");
    check(!parse_text("[Desktop Entry]\nType=Application\nName=No Exec\n", hidden),
          "missing Exec rejected");
    check(!parse_text("[Desktop Entry]\nType=Application\nExec=no-name %u\n", hidden),
          "missing Name rejected");
    check(!parse_text("[Desktop Entry]\nType=Application\nName=Only Code\nExec=%u\n", hidden),
          "empty Exec after cleaning rejected");
    check(!parse_text("Name=No Group\nExec=x\n", hidden), "missing group rejected");

    // [Desktop Action] before [Desktop Entry] must not leak either.
    DesktopApp rev;
    check(desktop::parse("rev.desktop",
                         "[Desktop Action z]\nName=Wrong\nExec=wrong %u\n\n"
                         "[Desktop Entry]\nType=Application\nName=Right\nExec=right\n",
                         rev),
          "reverse group order parses");
    eq(rev.name, "Right", "action group before entry ignored");
    eq(rev.exec, "right", "action exec before entry ignored");

    // ---------------------------------------------------------- mime_match
    check(desktop::mime_match("text/plain", "text/plain"), "exact mime");
    check(desktop::mime_match("text/*", "text/plain"), "type wildcard");
    check(desktop::mime_match("*/*", "application/pdf"), "global wildcard");
    check(!desktop::mime_match("image/*", "text/plain"), "wildcard mismatch");

    // ---------------------------------------------------------- catalog
    desktop::Catalog c;
    c.set_dirs({local, root});
    check(c.refresh(true), "first refresh reads");
    const unsigned gen = c.generation();
    check(!c.refresh(), "second refresh is cached");
    check(c.generation() == gen, "cached refresh keeps generation");

    eq(std::to_string(c.apps().size()), "10", "visible app count");
    if (const DesktopApp *l = c.find("dillo.desktop")) {
        eq(l->name, "Дилло (локальный)", "local dir shadows system");
        eq(l->exec, "/usr/local/bin/dillo", "local exec");
        eq(l->path, local + "/dillo.desktop", "path tracks the source dir");
    } else {
        check(false, "dillo found");
    }
    check(!c.find("panel.desktop"), "NoDisplay filtered");
    check(!c.find("gone.desktop"), "Hidden filtered");
    check(!c.find("link.desktop"), "Link filtered");
    check(!c.find("broken.desktop"), "broken filtered");

    for (size_t i = 1; i < c.apps().size(); i++)
        check(c.apps()[i - 1].name <= c.apps()[i].name, "catalog sorted by name");

    eq(ids(c.handlers("text/plain")), "mousepad.desktop,wild.desktop",
       "handlers: exact before wildcard");
    eq(ids(c.handlers("image/png")), "gpicview.desktop,wild.desktop",
       "handlers: image wildcard");
    eq(ids(c.handlers("application/pdf")), "mupdf.desktop,wild.desktop",
       "handlers: pdf");
    eq(ids(c.handlers("text/html")), "dillo.desktop,wild.desktop",
       "handlers: html");

    // The system dir alone still carries the scheme handler MimeType.
    desktop::Catalog sys;
    sys.set_dirs({root});
    sys.refresh(true);
    eq(ids(sys.handlers("x-scheme-handler/http")), "dillo.desktop,wild.desktop",
       "handlers: exact x-scheme-handler");
    eq(ids(c.handlers("application/x-nothing")), "wild.desktop",
       "handlers: */* only");

    const std::vector<std::string> types = c.mime_types();
    auto has_type = [&types](const char *t) {
        for (const std::string &s : types) if (s == t) return true;
        return false;
    };
    check(has_type("text/plain"), "mime_types has text/plain");
    check(has_type("image/*"), "mime_types has image/*");
    check(has_type("*/*"), "mime_types has */*");

    if (const DesktopApp *pdf = c.find("mupdf.desktop")) {
        eq(desktop::command_line(*pdf), "mupdf", "command_line without a path");
        eq(desktop::command_line(*pdf, "/media/sd/doc.pdf"),
           "mupdf -- /media/sd/doc.pdf", "command_line substitutes the path");
    } else {
        check(false, "mupdf found");
    }

    // ---------------------------------------------------------- change detect
    char tmpl[] = "/tmp/graphite-desktop-XXXXXX";
    char *tmp = mkdtemp(tmpl);
    check(tmp != nullptr, "mkdtemp");
    if (tmp) {
        const std::string dir(tmp);
        check(put(dir + "/a.desktop",
                  "[Desktop Entry]\nType=Application\nName=Alpha\nExec=alpha %u\n"),
              "write first .desktop");
        desktop::Catalog t;
        t.set_dirs({dir});
        check(t.refresh(true), "temp refresh reads");
        eq(std::to_string(t.apps().size()), "1", "temp has one app");
        check(!t.refresh(), "temp refresh cached");

        check(put(dir + "/b.desktop",
                  "[Desktop Entry]\nType=Application\nName=Beta\nExec=beta\n"),
              "write second .desktop");
        check(t.refresh(), "new file triggers a reload");
        eq(std::to_string(t.apps().size()), "2", "temp has two apps after reload");

        check(put(dir + "/a.desktop",
                  "[Desktop Entry]\nType=Application\nName=Alpha Renamed\nExec=alpha\n"),
              "rewrite first .desktop");
        check(t.refresh(), "rewritten file triggers a reload");
        if (const DesktopApp *x = t.find("a.desktop"))
            eq(x->name, "Alpha Renamed", "rewritten entry re-read");
        else
            check(false, "a.desktop still found");

        DesktopApp unsafe;
        unsafe.path = dir + "/a.desktop";
        unsafe.exec_raw = "mousepad";
        check(!desktop::launch_allowed(unsafe), "user-writable desktop rejected");
    }

    if (g_fail) {
        std::fprintf(stderr, "desktop_test: %d FAILURE(S)\n", g_fail);
        return 1;
    }
    std::puts("desktop_test: PASS");
    return 0;
}
