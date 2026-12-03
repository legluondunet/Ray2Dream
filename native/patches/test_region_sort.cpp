#include "dream/render/region_sort.h"
#include <vector>
#include <array>
#include <cstdio>
#include <fstream>
#include <cassert>
using namespace dream::render;
int main(int argc,char** argv){
    std::array<std::uint32_t,2048> regs{};std::vector<std::uint8_t> v(0x800000);unsigned tests=0;
    auto check=[&](RegionSort expected){assert(region_sort(regs.data(),v.data(),v.size())==expected);++tests;};
    auto wr=[&](unsigned a,unsigned x){a&=0x7ffffc;auto off=(a&0x3ffffc)*2+((a>>22)&1)*4;std::memcpy(v.data()+off,&x,4);};
    auto entry=[&](unsigned a,unsigned h,bool empty=false){wr(a,h);for(unsigned i=1;i<=5;i++)wr(a+i*4,empty?0x80000000u:0x1000u);};
    check(RegionSort::Unknown);regs[0x7c/4]=1u<<21;regs[0x2c/4]=0x400100;
    unsigned a=regs[0x2c/4];entry(a,1u<<28,true);entry(a+24,0);entry(a+48,0x80000004);check(RegionSort::Auto);
    entry(a+24,1u<<29);entry(a+48,0xa0000004);check(RegionSort::PreSort);
    entry(a+48,0x80000004);check(RegionSort::Unknown);
    entry(a+24,0);entry(a+48,0x80000000);check(RegionSort::Unknown);
    entry(a+48,0xc0000004);check(RegionSort::Unknown);
    entry(a+48,0x90000004);check(RegionSort::Unknown);
    entry(a+48,0x80000004);check(RegionSort::Auto);
    assert(region_sort(regs.data(),v.data(),v.size()-1)==RegionSort::Unknown);++tests;
    // Test actual captured arrays when passed explicitly; no game data is part of this test.
    for(int i=1;i+1<argc;i+=2){std::ifstream vr(argv[i],std::ios::binary),rg(argv[i+1],std::ios::binary);assert(vr.read(reinterpret_cast<char*>(v.data()),v.size()));assert(rg.read(reinterpret_cast<char*>(regs.data()),sizeof regs));check(RegionSort::Auto);std::printf("Captured uniform auto-sort: %s\n",argv[i]);}
    std::printf("Region sort: %u checks passed\n",tests);
}
