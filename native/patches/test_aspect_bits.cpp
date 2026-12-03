#include "aspect_probe.hpp"
#include <cassert>
#include <string>
#include <cstdio>
int main(){
 ray2dream::AspectProbe p;
 // Test50 real labels: wide at 1,3,7; fifth is mislabelled.
 for(unsigned i=0;i<7;++i){
  bool expected=(i%2)==0,actual=(i==0||i==2||i==6);
  std::uint8_t d[16]{}; d[0]=std::uint8_t((i<<1)|(actual?1:0)); d[1]=0xFF; d[4]=actual?0:255; d[8]=i;
  p.record(expected,d,sizeof d);
 }
 FILE* f=tmpfile(); assert(f); p.report(f); rewind(f); std::string s; char b[256];while(fgets(b,sizeof b,f))s+=b;fclose(f);
 assert(p.sample_count()==7);
 assert(s.find("bit 0x0c000000 0 setmask=045 errors=1")!=std::string::npos);
 assert(s.find("pattern flag 0x0c000000")==std::string::npos);
 assert(s.find("bit 0x0c000001")==std::string::npos);
 assert(s.find("bit 0x0c000004 7 setmask=03a errors=1")!=std::string::npos);
 assert(s.find("pattern word 0x0c000004 00000000 000000ff mask=03a errors=1")!=std::string::npos);
 std::puts("6 checks passed (packed flag, actual Test50 labels, inverse and constant)");
}
