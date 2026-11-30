#include "notes_search.h"
#include <algorithm>

namespace NotesSearch {
std::string fold(const std::string &s) {
    std::string o;
    for (size_t i=0;i<s.size();) {
        unsigned char c=(unsigned char)s[i];
        if (c>='A' && c<='Z') { o+=(char)(c+32); ++i; continue; }
        if (c==0xD0 && i+1<s.size()) {
            unsigned char d=(unsigned char)s[i+1];
            if (d>=0x80 && d<=0x8F) { o+=(char)0xD1; o+=(char)(d+0x10); i+=2; continue; }
            if (d>=0x90 && d<=0x9F) { o+=(char)0xD0; o+=(char)(d+0x20); i+=2; continue; }
            if (d>=0xA0 && d<=0xAF) { o+=(char)0xD1; o+=(char)(d-0x20); i+=2; continue; }
            if (d>=0xB0 && d<=0xBF) { o+=(char)0xD0; o+=(char)d; i+=2; continue; }
        }
        if (c==0xD1 && i+1<s.size()) {
            unsigned char d=(unsigned char)s[i+1];
            if (d>=0x80 && d<=0x9F) { o+=(char)0xD1; o+=(char)d; i+=2; continue; }
        }
        if (c==0xD1 && i+1<s.size() && (unsigned char)s[i+1]==0x91) { o+=(char)0xD1; o+=(char)0x91; i+=2; continue; }
        o+=s[i++];
    }
    return o;
}
bool contains(const std::string &s,const std::string &q) { return fold(s).find(fold(q))!=std::string::npos; }
bool consume(Reader &r,unsigned gen,const char *data,size_t n,size_t budget) {
    if (gen!=r.generation) { r.pending.clear(); return false; }
    size_t take=std::min(n,budget);
    if (r.file_bytes+take>MaxFileBytes || r.total_bytes+take>MaxTotalBytes) { r.incomplete=true; return false; }
    r.pending.append(data,take); r.file_bytes+=take; r.total_bytes+=take;
    return take==n;
}
}
