#include "dream/render/oit_fragment.h"
#include <cassert>
#include <initializer_list>
#include <cstdio>
#include <bit>
using namespace dream::render;
int main(){unsigned n=0;auto check=[&](bool v){assert(v);++n;};
for(auto order:{0u,1u,15u,16u,65535u,65536u,0x00ffffffu,oit_order_limit-2,oit_order_limit-1})for(unsigned f=0;f<64;++f){auto packed=oit_pack_order(order,f);check(oit_unpack_order(packed)==order);check(oit_unpack_factors(packed)==f);}
for(auto order:{0u,1u,65535u,oit_order_limit-2})for(unsigned a=0;a<64;++a)for(unsigned b=0;b<64;++b)check(oit_unpack_order(oit_pack_order(order,a))<oit_unpack_order(oit_pack_order(order+1,b)));
check(oit_draw_fits(0,oit_order_limit));check(oit_draw_fits(oit_order_limit-4,4));check(!oit_draw_fits(oit_order_limit-4,5));check(!oit_draw_fits(oit_order_limit,1));check(!oit_draw_fits(UINT32_MAX,1));check(!oit_draw_fits(1,UINT32_MAX));check(oit_draw_fits(oit_order_limit,0));
PackedOitFragment fragment{std::bit_cast<float>(0x3e123456u),oit_pack_order(oit_order_limit-1,63),0x87654321};check(sizeof fragment==12);check(std::bit_cast<unsigned>(fragment.depth)==0x3e123456u);check(fragment.colour==0x87654321u);check(oit_unpack_order(fragment.order_factors)==oit_order_limit-1);check(oit_unpack_factors(fragment.order_factors)==63);
std::printf("Packed OIT: %u/%u checks passed\n",n,n);
}
