#include "mime.h"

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
    std::puts("mime_test: PASS");
    return 0;
}
