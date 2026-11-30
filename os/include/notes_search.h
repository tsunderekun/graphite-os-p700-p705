#pragma once
#include <string>
#include <vector>
#include <cstddef>

namespace NotesSearch {
constexpr size_t MaxFiles = 50, MaxFileBytes = 256u * 1024u, MaxTotalBytes = 4u * 1024u * 1024u;
std::string fold(const std::string &s);
bool contains(const std::string &text, const std::string &query);
struct Reader {
    size_t index = 0, file_bytes = 0, total_bytes = 0;
    unsigned generation = 0;
    bool incomplete = false;
    std::string pending;
};
// Processes at most budget bytes from one file. Caller opens/closes FILE and
// advances index when done; generation mismatch cancels stale work.
bool consume(Reader &r, unsigned generation, const char *data, size_t n, size_t budget);
}
