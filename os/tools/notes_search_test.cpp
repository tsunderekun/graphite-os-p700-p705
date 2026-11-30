#include "notes_search.h"
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>
#include <unistd.h>

int main() {
    assert(NotesSearch::contains("\xD0\x81\xD0\x96 \xD0\xB8 \xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82", "\xD1\x91\xD0\xB6 \xD0\x98 \xD0\x9F\xD0\xA0\xD0\x98\xD0\x92\xD0\x95\xD0\xA2"));
    assert(NotesSearch::contains("Readme.MD", "README"));
    char tmp[]="/tmp/notes-search-XXXXXX"; int fd=mkstemp(tmp); assert(fd>=0);
    std::string body="prefix target suffix"; assert(write(fd,body.data(),body.size())==(ssize_t)body.size()); close(fd);
    FILE *f=fopen(tmp,"rb"); assert(f); char b[4096]; size_t n=fread(b,1,sizeof b,f); fclose(f); unlink(tmp);
    NotesSearch::Reader r; r.generation=7; assert(NotesSearch::consume(r,7,b,n,4096));
    assert(NotesSearch::contains(r.pending,"TARGET"));
    assert(!NotesSearch::consume(r,8,b,n,4096));
    assert(NotesSearch::MaxFiles==50 && NotesSearch::MaxFileBytes==256u*1024u && NotesSearch::MaxTotalBytes==4u*1024u*1024u);
    std::string broken("\xff\xfe\x80",3); assert(!NotesSearch::contains(broken,"safe"));
    NotesSearch::Reader lim; lim.generation=1; std::string chunk(4096,'x');
    for(size_t i=0;i<NotesSearch::MaxFileBytes/4096;++i) assert(NotesSearch::consume(lim,1,chunk.data(),chunk.size(),4096));
    assert(!NotesSearch::consume(lim,1,chunk.data(),chunk.size(),4096));
}
