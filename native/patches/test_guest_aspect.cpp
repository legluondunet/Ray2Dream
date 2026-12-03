#include "guest_aspect.hpp"
#include <vector>
#include <cassert>
#include <cstdio>
int main(){using namespace ray2dream;std::vector<std::uint8_t> r(0x0c52dc+12);auto p=0x0c52dc;auto w=[&](unsigned o,unsigned v){for(int i=0;i<4;i++)r[p+o+i]=v>>(8*i);};auto get=[&]{return guest_aspect(r.data(),r.size());};assert(get()==GuestAspect::Unknown);assert(guest_aspect(nullptr,0)==GuestAspect::Unknown);assert(guest_aspect(r.data(),p+11)==GuestAspect::Unknown);w(4,0x3f800000);w(8,0x3f800000);assert(get()==GuestAspect::Original);r[p]=1;assert(get()==GuestAspect::Unknown);w(4,0x3f999999);assert(get()==GuestAspect::Unknown);w(8,0x3f555555);assert(get()==GuestAspect::Wide);r[p]=2;assert(get()==GuestAspect::Unknown);r[p]=0;assert(get()==GuestAspect::Unknown);w(4,0x3f800000);w(8,0x3f800000);assert(get()==GuestAspect::Original);std::puts("10/10 guest aspect checks passed");}
