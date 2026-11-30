#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <set>
#include <utility>
#include <vector>

namespace files_search {
enum class StopReason { NoStop, EntryLimit, MatchLimit, DepthLimit, Deadline, DirectoryError, Cancelled };
struct Limits {
    size_t entries = 2000;
    size_t matches = 200;
    unsigned depth = 8;
    unsigned milliseconds = 2000;
};
struct Result {
    std::vector<std::string> paths;
    bool truncated = false;
    StopReason reason = StopReason::NoStop;
    bool done = false;
};
class Scanner {
public:
    Scanner(const std::string &root, const std::string &query,
            uint64_t generation, Limits limits = Limits());
    ~Scanner();
    Scanner(const Scanner &) = delete;
    Scanner &operator=(const Scanner &) = delete;
    // Process at most 48 directory entries / 8 ms. A changed generation cancels.
    const Result &tick(uint64_t generation);
    const Result &result() const { return result_; }
private:
    struct State;
    std::vector<State> stack_;
    std::string root_, query_;
    uint64_t generation_;
    Limits limits_;
    uint64_t started_ = 0;
    size_t entries_ = 0;
    std::set<std::pair<uint64_t,uint64_t>> seen_;
    Result result_;
};
}
