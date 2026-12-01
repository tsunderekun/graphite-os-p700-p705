#include "lock_auth.h"
#include "lock_guard.h"
#include <cassert>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

int main(){
 char dir[]="/tmp/graphite-pin-test-XXXXXX";assert(mkdtemp(dir));
 std::string path=std::string(dir)+"/pin";
 assert(!lock_auth::enabled(path.c_str()));
 assert(lock_auth::state(path.c_str())==lock_auth::State::Disabled);
 assert(lock_auth::verify("1234",path.c_str())==lock_auth::Result::NotEnabled);
 std::string empty=std::string(dir)+"/empty";FILE*f=fopen(empty.c_str(),"w");assert(f);fclose(f);chmod(empty.c_str(),0600);
 assert(lock_auth::state(empty.c_str())==lock_auth::State::Error);
 assert(lock_auth::enabled(empty.c_str()));
 assert(lock_auth::verify("1234",empty.c_str())==lock_auth::Result::InvalidFile);
 assert(!lock_guard::unlock_swipe(lock_auth::enabled(empty.c_str()),0,-200,true));
 std::string wrong_mode=std::string(dir)+"/mode";f=fopen(wrong_mode.c_str(),"w");assert(f);fputs("00000000000000000000000000000000\n32ca8bc0c04764b158d619eea6fd4a8adebc4b50a25e1b09574e7c4764ff0236\n",f);fclose(f);chmod(wrong_mode.c_str(),0644);
 assert(lock_auth::state(wrong_mode.c_str())==lock_auth::State::Error);
 assert(lock_auth::enabled(wrong_mode.c_str()));
 assert(lock_auth::verify("1234",wrong_mode.c_str())==lock_auth::Result::InvalidFile);
 assert(!lock_guard::unlock_swipe(lock_auth::enabled(wrong_mode.c_str()),0,-200,true));
 std::string unreadable=std::string(dir)+"/unreadable";f=fopen(unreadable.c_str(),"w");assert(f);fputs("00000000000000000000000000000000\n32ca8bc0c04764b158d619eea6fd4a8adebc4b50a25e1b09574e7c4764ff0236\n",f);fclose(f);chmod(unreadable.c_str(),0000);
 if(access(unreadable.c_str(),R_OK)!=0){
  assert(lock_auth::state(unreadable.c_str())==lock_auth::State::Error);
  assert(lock_auth::enabled(unreadable.c_str()));
  assert(lock_auth::verify("1234",unreadable.c_str())==lock_auth::Result::InvalidFile);
 } // Root can read mode-000 files; run as an unprivileged user for coverage.
 assert(lock_auth::set("12x4",path.c_str())==lock_auth::Result::InvalidPin);
 assert(lock_auth::set("1234",path.c_str())==lock_auth::Result::Ok);
 assert(lock_auth::enabled(path.c_str()));
 struct stat st{};assert(stat(path.c_str(),&st)==0&&(st.st_mode&0777)==0600);
 assert(lock_auth::verify("1234",path.c_str())==lock_auth::Result::Ok);
 assert(lock_auth::verify("4321",path.c_str())==lock_auth::Result::WrongPin);
 assert(lock_auth::set("98765432",path.c_str())==lock_auth::Result::Ok);
 assert(lock_auth::verify("98765432",path.c_str())==lock_auth::Result::Ok);
 assert(lock_auth::clear("0000",path.c_str())==lock_auth::Result::WrongPin);
 assert(lock_auth::clear("98765432",path.c_str())==lock_auth::Result::Ok);
 assert(!lock_auth::enabled(path.c_str()));
 assert(lock_auth::set("1234",dir)==lock_auth::Result::IoError); // directory cannot be replaced
 std::string bad=std::string(dir)+"/bad";f=fopen(bad.c_str(),"w");assert(f);fputs("bad\n",f);fclose(f);chmod(bad.c_str(),0600);
 assert(lock_auth::state(bad.c_str())==lock_auth::State::Error);
 assert(lock_auth::enabled(bad.c_str()));
 assert(lock_auth::verify("1234",bad.c_str())==lock_auth::Result::InvalidFile);
 assert(!lock_guard::unlock_swipe(lock_auth::enabled(bad.c_str()),0,-200,true));
 // Standard SHA-256 vector: pin file written by an external tool must verify.
 std::string vec=std::string(dir)+"/vec";
 f=fopen(vec.c_str(),"w");assert(f);
 fputs("00000000000000000000000000000000\n32ca8bc0c04764b158d619eea6fd4a8adebc4b50a25e1b09574e7c4764ff0236\n",f);
 fclose(f);chmod(vec.c_str(),0600);
 assert(lock_auth::verify("1234",vec.c_str())==lock_auth::Result::Ok);
 assert(lock_auth::verify("4321",vec.c_str())==lock_auth::Result::WrongPin);
 unlink(vec.c_str());
 lock_auth::AttemptLimiter limiter;
 for(unsigned i=0;i<4;i++)assert(!limiter.reject(1000));
 assert(!limiter.blocked(1000));
 assert(!limiter.reject(1000));assert(limiter.blocked(1000));
 assert(limiter.blocked(30999));assert(!limiter.blocked(31000));
 unlink(bad.c_str());unlink(empty.c_str());unlink(wrong_mode.c_str());unlink(unreadable.c_str());rmdir(dir);return 0;
}
