#include "aspect_probe.hpp"
#include <cassert>
#include <string>
#include <cstdio>
int main(){
 ray2dream::AspectProbe p;
 // Same pattern as Test49: labels 4 and 6 incorrectly narrow.
 for(unsigned i=0;i<9;++i){
  bool label=(i%2==0); bool actual=i!=1&&i!=7;
  std::uint8_t data[16]{}; data[0]=actual?1:0; data[4]=actual?0:1; data[8]=i; data[12]=7;
  p.record(label,data,sizeof data);
 }
 assert(!p.candidate(0)); assert(p.sample_count()==9);
 FILE* f=tmpfile(); assert(f); p.report(f); rewind(f); std::string s; char b[256];while(fgets(b,sizeof b,f))s+=b;fclose(f);
 assert(s.find("pattern flag 0x0c000000 1 0 mask=082 errors=2")!=std::string::npos);
 assert(s.find("pattern flag 0x0c000004 0 1 mask=082 errors=2")!=std::string::npos);
 assert(s.find("pattern word 0x0c000000 00000001 00000000 mask=082 errors=2")!=std::string::npos);
 assert(s.find("pattern flag 0x0c000008")==std::string::npos);
 assert(s.find("pattern flag 0x0c00000c")==std::string::npos);
 std::puts(s.c_str()); std::uint8_t d[16]{};for(int i=0;i<5;++i)p.record(false,d,16);assert(p.sample_count()==12);
 puts("8 checks passed");
}
