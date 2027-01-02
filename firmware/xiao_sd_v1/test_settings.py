"""Compile the real V1 policy parser and persistence path with a RAM Preferences double."""
import os
from pathlib import Path
import runpy
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
PROGRAM = r'''
#include <cassert>
#include <string>
#include <cstring>
#include <cstdio>
#include <cstdint>
static std::string flash;
static unsigned writes=0;
static bool writable=true;
static unsigned legacy=2;
struct Preferences {
  bool begin(const char* ns,bool readonly) {assert(!strcmp(ns,"v1delivery"));return readonly||writable;}
  void end(){}
  unsigned getUChar(const char* key,unsigned) {assert(!strcmp(key,"timing"));return legacy;}
  size_t putString(const char* key,const char* raw) {
    assert(!strcmp(key,"policy1"));flash=raw;writes++;return flash.size();
  }
  size_t getString(const char* key,char* out,size_t n) {
    assert(!strcmp(key,"policy1"));
    if(flash.empty() || flash.size()>=n)return 0;
    memcpy(out,flash.c_str(),flash.size()+1);
    return flash.size()+1;
  }
};
#define V1_SETTINGS_HOST
#include "Settings.h"
using namespace Settings;
int main(int argc,char** argv) {
  assert(argc==4);
  begin();
  assert(current.mode==Mode::Near && !current.alerts && current.v3Threshold==2000 && current.freshness==120);
  assert(scoreThreshold()==38.009174833370665);
  legacy=1;begin();
  assert(current.mode==Mode::Morning && current.revision==0);
  Policy p, old=current;
  char buf[Capacity];
  for(int i=1;i<argc;i++) {
    assert(parse(argv[i],p) && p.revision==uint32_t(i));
    assert(format(p,buf,sizeof(buf)) && !strcmp(buf,argv[i]));
    assert(!format(p,buf,3));
    assert(equal(response(current,argv[i],strlen(argv[i])),p));
    assert(equal(response(current,argv[i],strlen(argv[i])-1),current));
    writable=false;
    assert(!apply(p) && equal(current,old));
    writable=true;
    assert(apply(p) && apply(p) && writes==unsigned(i));
    current=Policy{};begin();
    assert(equal(current,p) && !apply(old));
    old=current;
  }
  assert(scoreThreshold()==45.5 && current.alerts);
  assert(equal(response(current,argv[1],strlen(argv[1])),current));
  assert(!parse(nullptr,p));
  for(auto raw : {"", "near-event", "P1,1,near-event,1,1,1", "P1,01,morning,1,1,1,1",
    "P1,-1,morning,1,1,1,1", "P1,2147483648,morning,1,1,1,1", "P1,99999999999999999999,morning,1,1,1,1",
    "P2,1,near-event,1,0,1,1", "P1,1,night,1,0,1,1", "P1,1,morning,1,0,1,1\n",
    "P1,1,morning,0,1,1,1", "P1,1,morning,1000001,1,1,1", "P1,1,morning,1,2,1,1",
    "P1,1,morning,1,1,10001,1", "P1,1,morning,1,1,1,301", "P1,1,morning,1,1,1,0",
    "P1,1,morning,1,1,0,1", "P1,1,morning,1,1,1,1,2"}) {
    assert(!parse(raw,p) && equal(p,old));
  }
  assert(parse("P1,2147483647,strict-night,1000000,1,10000,300",p));
  p.freshness=0;
  assert(!apply(p) && writes==3);
  flash="not a policy";begin();
  assert(current.revision==0 && !current.alerts && current.mode==Mode::Morning);
  puts("V1 policy parsing, cross-language wire, persistence, migration, stale revision and write-failure checks passed.");
}
'''


def main():
    include = HERE if (HERE / "Settings.h").exists() else HERE / "xiao_bat_overnight"
    api = runpy.run_path(str(HERE / "remote" / "v1_policy.py"))
    messages = [api["v1_wire"](dict(api["V1_DEFAULT"], mode=mode, revision=i,
                                    notifications_enabled=i == 3, pulse_milli=45500))
                for i, mode in enumerate(api["V1_MODES"], start=1)]
    with tempfile.TemporaryDirectory(dir=HERE) as folder:
        tmp = Path(folder)
        src = tmp / "settings.cpp"
        src.write_text(PROGRAM, encoding="utf-8")
        exe = tmp / ("settings.exe" if os.name == "nt" else "settings")
        if os.name == "nt":
            cmd = ["cl", "/nologo", "/std:c++17", "/EHsc", "/W4", "/I" + str(include), str(src), "/Fe:" + str(exe)]
        else:
            cmd = [os.environ.get("CXX", "c++"), "-std=c++11", "-Wall", "-Wextra", "-I", str(include), str(src), "-o", str(exe)]
        subprocess.run(cmd, cwd=tmp, check=True)
        subprocess.run([str(exe), *messages], cwd=tmp, check=True)


if __name__ == "__main__":
    main()

