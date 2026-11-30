#include "files_search.h"
#include <cassert>
#include <cstdlib>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>
int main() {
    char t[]="/tmp/gs-search-XXXXXX"; char *root=mkdtemp(t); assert(root);
    std::string r=root; mkdir((r+"/sub").c_str(),0700); mkdir((r+"/sub/deep").c_str(),0700);
    std::ofstream(r+"/sub/Ёж.txt").put('x'); std::ofstream(r+"/sub/deep/alpha").put('x');
    std::string invalid=r+"/bad-"; invalid.push_back((char)0xff); std::ofstream(invalid).put('x');
    symlink(r.c_str(),(r+"/sub/deep/loop").c_str());
    files_search::Scanner s(r,"ёж",1); while(!s.result().done) s.tick(1);
    assert(s.result().paths.size()==1 && !s.result().truncated);
    files_search::Scanner cancelled(r,"alpha",2); cancelled.tick(3);
    assert(cancelled.result().done && cancelled.result().reason==files_search::StopReason::Cancelled);
    files_search::Limits lim; lim.entries=1;
    files_search::Scanner capped(r,"x",4,lim); while(!capped.result().done) capped.tick(4);
    assert(capped.result().truncated && capped.result().reason==files_search::StopReason::EntryLimit);
    return 0;
}
