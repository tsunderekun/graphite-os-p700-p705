#include "mime.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cstring>

namespace {
bool suffix(const std::string &s, const char *v) {
    size_t n = std::strlen(v);
    return s.size() >= n && s.compare(s.size() - n, n, v) == 0;
}
}

FileKind mime_detect(const std::string &path) {
    std::string name = path.substr(path.find_last_of('/') == std::string::npos
                                       ? 0 : path.find_last_of('/') + 1);
    for (char &c : name)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    bool txt = suffix(name, ".txt");
    bool fb2 = suffix(name, ".fb2") && !suffix(name, ".fb2.zip");
    bool zip = suffix(name, ".fb2.zip");
    bool png_hint = suffix(name, ".png");
    bool jpeg_hint = suffix(name, ".jpg") || suffix(name, ".jpeg");

    int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return FileKind::Unknown;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        return FileKind::Unknown;
    }
    unsigned char b[512]{};
    ssize_t n;
    do { n = ::read(fd, b, sizeof b); } while (n < 0 && errno == EINTR);
    ::close(fd);
    if (n < 0) return FileKind::Unknown;
    const size_t len = static_cast<size_t>(n);
    static const unsigned char png_sig[] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    if (len >= sizeof png_sig && std::memcmp(b, png_sig, sizeof png_sig) == 0)
        return png_hint ? FileKind::Png : FileKind::Unknown;
    if (len >= 3 && b[0] == 0xff && b[1] == 0xd8 && b[2] == 0xff)
        return jpeg_hint ? FileKind::Jpeg : FileKind::Unknown;
    if (len >= 4 && b[0] == 'P' && b[1] == 'K' && b[2] == 3 && b[3] == 4)
        return zip ? FileKind::Fb2Zip : FileKind::Unknown;

    bool binary = std::memchr(b, 0, len) != nullptr;
    if (binary) return FileKind::Unknown;
    size_t i = 0;
    if (len >= 3 && b[0] == 0xef && b[1] == 0xbb && b[2] == 0xbf) i = 3;
    while (i < len && (b[i] == ' ' || b[i] == '\t' || b[i] == '\r' || b[i] == '\n')) ++i;
    bool xml = i < len && b[i] == '<';
    if (fb2 && xml) {
        const char marker[] = "FictionBook";
        for (size_t k = i; k + sizeof(marker) - 1 <= len; ++k)
            if (std::memcmp(b + k, marker, sizeof(marker) - 1) == 0)
                return FileKind::Fb2;
        return FileKind::Unknown;
    }
    if (txt) return FileKind::Text;
    return FileKind::Unknown;
}
