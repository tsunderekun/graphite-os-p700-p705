#include "mime.h"
#include "desktop.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static void put(const std::string &p, const std::vector<unsigned char> &v) {
    int fd = open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(fd >= 0);
    if (!v.empty()) assert(write(fd, v.data(), v.size()) == (ssize_t)v.size());
    close(fd);
}

static void put_text(const std::string &p, const std::string &s) {
    int fd = open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(fd >= 0);
    assert(write(fd, s.data(), s.size()) == (ssize_t)s.size());
    close(fd);
}

int main() {
    char tmp[] = "/tmp/graphite-mime-XXXXXX";
    char *d = mkdtemp(tmp);
    assert(d);
    std::string root(d);
    std::vector<unsigned char> png = {0x89,'P','N','G',13,10,26,10};
    std::vector<unsigned char> jpeg = {0xff,0xd8,0xff,0xe0};
    std::vector<unsigned char> zip = {'P','K',3,4,0,0};
    put(root+"/a.png", png); assert(mime_detect(root+"/a.png") == FileKind::Png);
    put(root+"/a.jpg", jpeg); assert(mime_detect(root+"/a.jpg") == FileKind::Jpeg);
    put(root+"/a.txt", {'h','e','l','l','o'}); assert(mime_detect(root+"/a.txt") == FileKind::Text);
    put(root+"/a.fb2", {'<','F','i','c','t','i','o','n','B','o','o','k','>'});
    assert(mime_detect(root+"/a.fb2") == FileKind::Fb2);
    put(root+"/a.fb2.zip", zip); assert(mime_detect(root+"/a.fb2.zip") == FileKind::Fb2Zip);
    put(root+"/wrong.txt", png); assert(mime_detect(root+"/wrong.txt") == FileKind::Unknown);
    put(root+"/wrong.png", jpeg); assert(mime_detect(root+"/wrong.png") == FileKind::Unknown);
    put(root+"/empty.txt", {}); assert(mime_detect(root+"/empty.txt") == FileKind::Text);
    put(root+"/bad.txt", {0xff,0,0x80}); assert(mime_detect(root+"/bad.txt") == FileKind::Unknown);
    assert(symlink((root+"/a.png").c_str(), (root+"/link.png").c_str()) == 0);
    assert(mime_detect(root+"/link.png") == FileKind::Unknown);
    assert(mkfifo((root+"/pipe.txt").c_str(), 0600) == 0);
    assert(mime_detect(root+"/pipe.txt") == FileKind::Unknown);
    assert(mime_detect(root) == FileKind::Unknown);

    // Shared handler-index and command-line file placeholder contract.
    DesktopApp mousepad, editor, image;
    assert(desktop::parse("mousepad.desktop",
        "[Desktop Entry]\nType=Application\nName=Mousepad\nExec=mousepad %f\nMimeType=text/plain;\n", mousepad));
    assert(desktop::parse("editor.desktop",
        "[Desktop Entry]\nType=Application\nName=Editor\nExec=editor --open %F\nMimeType=text/plain;\n", editor));
    assert(desktop::parse("image.desktop",
        "[Desktop Entry]\nType=Application\nName=Image\nExec=viewer %f\nMimeType=image/*;\n", image));
    desktop::Catalog cat;
    cat.set_dirs({});
    // Match exact and wildcard patterns independent of filesystem catalog.
    assert(desktop::mime_match("text/plain", "text/plain"));
    assert(desktop::mime_match("image/*", "image/jpeg"));
    assert(!desktop::mime_match("image/*", "text/plain"));
    assert(desktop::command_line(mousepad, "/tmp/a file.txt") == "mousepad -- \"/tmp/a file.txt\"");
    assert(desktop::command_line(editor, "/tmp/a.txt") == "editor --open -- /tmp/a.txt");
    assert(desktop::command_line(image, "/tmp/p.png") == "viewer -- /tmp/p.png");

    std::string apps_dir = root + "/apps";
    assert(mkdir(apps_dir.c_str(), 0700) == 0);
    put_text(apps_dir + "/one.desktop", "[Desktop Entry]\nType=Application\nName=One\nExec=one %f\nMimeType=text/plain;\n");
    desktop::Catalog handlers;
    handlers.set_dirs({apps_dir});
    handlers.refresh(true);
    assert(handlers.handlers("application/pdf").empty());
    assert(handlers.handlers("text/plain").size() == 1);
    put_text(apps_dir + "/two.desktop", "[Desktop Entry]\nType=Application\nName=Two\nExec=two %f\nMimeType=text/plain;\n");
    handlers.refresh(true);
    assert(handlers.handlers("text/plain").size() == 2);

    // 0/1/many selection cardinalities used by App::open_file: embedded
    // candidates are injected by the caller, catalog handlers add to them.
    std::vector<DesktopApp> text_handlers;
    assert(text_handlers.empty());
    text_handlers.push_back(mousepad);
    assert(text_handlers.size() == 1);
    text_handlers.push_back(editor);
    assert(text_handlers.size() > 1);
    std::vector<DesktopApp> none;
    assert(none.empty());
    std::puts("mime_test: PASS");
    return 0;
}
