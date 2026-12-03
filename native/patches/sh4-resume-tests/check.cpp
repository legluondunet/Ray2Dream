#include "dream/runtime/sh4/abi.h"
#include <cstdio>
#include <limits>
using namespace dream; using namespace dream::sh4;
struct Hook:Hooks {
 unsigned seen=0; std::uint32_t saved=0;
 void on_poll(Ctx& c, Memory& m) override { ++seen; saved=c.pc; c.next_event=std::numeric_limits<std::uint64_t>::max(); nonlocal_return(c,m,c.pc); }
 void on_trapa(Ctx&,Memory&,std::uint32_t) override {std::abort();}
 void on_rte(Ctx&,Memory&) override {std::abort();}
 void on_untranslated(Ctx&,Memory&,std::uint32_t) override {std::abort();}
};
int main(){
 BareMemory m; Hook h; set_hooks(&h); unsigned failures=0;
 for(auto target:{0x0c010000u,0x0c010006u}) {
  Ctx c{}; c.pr=0x0c020000; c.r[0]=10; c.next_event=0; h.seen=0; h.saved=0;
  try {resume_at(c,m,target); ++failures;} catch(const NonLocalReturn& n){
   bool ok=(h.seen==1 && h.saved==target && n.pc==target && c.r[0]==10);
   std::printf("target=%08x saved=%08x nonlocal=%08x %s\n",target,h.saved,n.pc,ok?"PASS":"FAIL"); failures+=!ok;
  }
 }
 Ctx c{}; c.pr=0x0c020000; c.r[0]=10; c.next_event=std::numeric_limits<std::uint64_t>::max(); resume_at(c,m,0x0c010006); bool ok=c.r[0]==12; std::printf("continuation without interrupt: %s\n",ok?"PASS":"FAIL"); failures+=!ok;
 set_hooks(nullptr); return failures?1:0;
}
