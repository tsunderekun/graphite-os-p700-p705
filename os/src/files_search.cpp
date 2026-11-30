#include "files_search.h"
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#include <algorithm>
#include <cstring>
#include <cerrno>
#include <set>

namespace files_search {
namespace {
uint64_t ms_now() { timespec t{}; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec*1000+t.tv_nsec/1000000; }
std::vector<unsigned> folded(const std::string &s) {
    std::vector<unsigned> v;
    for (size_t i=0;i<s.size();) {
        unsigned char c=(unsigned char)s[i]; unsigned cp=0xfffd; size_t n=1;
        if(c<0x80) cp=c;
        else if(c>=0xc2&&c<=0xdf&&i+1<s.size()&&((unsigned char)s[i+1]&0xc0)==0x80) { cp=((c&31)<<6)|((unsigned char)s[i+1]&63); n=2; }
        else if(c>=0xe0&&c<=0xef&&i+2<s.size()&&((unsigned char)s[i+1]&0xc0)==0x80&&((unsigned char)s[i+2]&0xc0)==0x80) { cp=((c&15)<<12)|(((unsigned char)s[i+1]&63)<<6)|((unsigned char)s[i+2]&63); n=3; }
        else if(c>=0xf0&&c<=0xf4&&i+3<s.size()&&((unsigned char)s[i+1]&0xc0)==0x80&&((unsigned char)s[i+2]&0xc0)==0x80&&((unsigned char)s[i+3]&0xc0)==0x80) { cp=((c&7)<<18)|(((unsigned char)s[i+1]&63)<<12)|(((unsigned char)s[i+2]&63)<<6)|((unsigned char)s[i+3]&63); n=4; }
        if(cp>='A'&&cp<='Z') cp+=32;
        if(cp>=0x410&&cp<=0x42f) cp+=0x20;
        if(cp==0x401) cp=0x451;
        v.push_back(cp); i+=n;
    }
    return v;
}
bool contains(const std::string &name,const std::vector<unsigned>&q) {
    auto n=folded(name); return std::search(n.begin(),n.end(),q.begin(),q.end())!=n.end();
}
}
struct Scanner::State { DIR *dir=nullptr; std::string path; unsigned depth=0; };
Scanner::Scanner(const std::string &root,const std::string &query,uint64_t generation,Limits limits)
    : root_(root),query_(query),generation_(generation),limits_(limits) {
    struct stat st{}; DIR *d=opendir(root.c_str());
    if(!d || lstat(root.c_str(),&st)!=0 || !S_ISDIR(st.st_mode)) { if(d) closedir(d); result_.done=true; result_.truncated=true; result_.reason=StopReason::DirectoryError; return; }
    seen_.insert({(uint64_t)st.st_dev,(uint64_t)st.st_ino});
    started_=ms_now();
    stack_.push_back({d,root,0});
}
Scanner::~Scanner(){ for(auto &s:stack_) if(s.dir) closedir(s.dir); }
const Result &Scanner::tick(uint64_t generation) {
    if(result_.done) return result_;
    if(generation!=generation_) { result_.done=true; result_.reason=StopReason::Cancelled; return result_; }
    uint64_t end=ms_now()+8; size_t count=0;
    const auto q=folded(query_);
    while(!stack_.empty() && count<48 && ms_now()<=end) {
        State &s=stack_.back(); errno=0; dirent *e=readdir(s.dir);
        if(!e) { if(errno) { result_.truncated=true; result_.reason=StopReason::DirectoryError; } closedir(s.dir); stack_.pop_back(); continue; }
        if(!strcmp(e->d_name,".")||!strcmp(e->d_name,"..")) continue;
        if(++count, ++entries_ > limits_.entries) { result_.truncated=true; result_.reason=StopReason::EntryLimit; result_.done=true; break; }
        std::string name(e->d_name), p=s.path=="/"?s.path+name:s.path+"/"+name;
        struct stat st{}; if(lstat(p.c_str(),&st)!=0) continue;
        if(contains(name,q)) { result_.paths.push_back(p); if(result_.paths.size()>=limits_.matches) { result_.truncated=true; result_.reason=StopReason::MatchLimit; result_.done=true; break; } }
        if(S_ISDIR(st.st_mode) && s.depth<limits_.depth && seen_.insert({(uint64_t)st.st_dev,(uint64_t)st.st_ino}).second) {
            DIR *d=opendir(p.c_str()); if(d) stack_.push_back({d,p,s.depth+1}); else { result_.truncated=true; result_.reason=StopReason::DirectoryError; }
        } else if(S_ISDIR(st.st_mode) && s.depth>=limits_.depth) { result_.truncated=true; if(result_.reason==StopReason::NoStop) result_.reason=StopReason::DepthLimit; }
        if(ms_now()-started_>=limits_.milliseconds) { result_.truncated=true; result_.reason=StopReason::Deadline; result_.done=true; break; }
    }
    if(stack_.empty()) result_.done=true;
    if(!result_.done && ms_now()-started_>=limits_.milliseconds) { result_.truncated=true; result_.reason=StopReason::Deadline; result_.done=true; }
    if(result_.done) std::sort(result_.paths.begin(),result_.paths.end());
    return result_;
}
}
