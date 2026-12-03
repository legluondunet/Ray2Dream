#include "dream/render/render_resolution.h"
#include <cassert>
#include <cstdio>
using namespace dream::render;
int main(){
 unsigned n=0; auto check=[&](bool v){assert(v);++n;};
 auto test=[&](unsigned w,unsigned h,bool wide,unsigned ew,unsigned eh,std::uint64_t range=UINT64_MAX){
  auto r=adaptive_render_size(w,h,wide,range);check(r.width==ew && r.height==eh);
 };
 test(1920,1080,false,1440,1080);test(1920,1080,true,1920,1080);
 test(1280,720,false,960,720);test(1280,720,true,1280,720);
 test(960,720,false,960,720);test(960,720,true,960,540);
 test(2560,1440,false,1440,1080);test(2560,1440,true,1920,1080);
 test(3840,2160,false,1440,1080);test(3840,2160,true,1920,1080);
 test(2560,1080,true,1920,1080);test(1920,1200,false,1440,1080);
 test(800,600,true,800,450);test(801,601,false,800,600);
 test(0,1080,true,0,0);test(1920,0,false,0,0);test(3,3,false,0,0);
 test(1920,1080,false,1440,1080,298598400);
 test(1920,1080,true,1280,720,176947200);
 test(1920,1080,true,1904,1071,398131199);
 test(1920,1080,true,0,0,27647);
 check(oit_fragment_bytes(1440,1080)==298598400);
 check(same_size({1440,1080},{1440,1080}));check(!same_size({1440,1080},{1920,1080}));
 // Invariants and maximality over a range of odd sizes and storage constraints.
 for(unsigned w=17;w<4000;w+=83)for(unsigned h=11;h<2200;h+=71)for(bool wide:{false,true})for(auto range:{UINT64_C(134217728),UINT64_C(398131200)}){
  const auto r=adaptive_render_size(w,h,wide,range);
  const unsigned x=wide?16:4,y=wide?9:3;
  check(r.width<=w&&r.height<=h&&r.width<=1920&&r.height<=1080&&r.width*y==r.height*x&&oit_fragment_bytes(r.width,r.height)<=range);
  check(r.width+x>w||r.height+y>h||r.width+x>1920||r.height+y>1080||oit_fragment_bytes(r.width+x,r.height+y)>range);
 }
 std::printf("Adaptive resolution: %u/%u checks passed\n",n,n);
}
