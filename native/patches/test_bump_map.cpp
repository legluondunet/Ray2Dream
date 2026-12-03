#include "dream/render/display_list.h"
#include "dream/render/texture.h"
#include <array>
#include <bit>
#include <cstdio>
#include <vector>
using namespace dream::render;
using u32=std::uint32_t;
static unsigned n=0,fail=0;
static void check(bool b,const char*s){++n;if(!b){++fail;printf("FAIL %s\n",s);}}
int main(){
 TextureInfo t;std::vector<std::uint8_t> v(4096);std::vector<u32> px;
 check(describe_texture(4u<<27,0,0,t),"describe");
 for(unsigned i=0;i<64;i++){v[2*i]=0x23;v[2*i+1]=0x81;}
 check(decode_texture(t,v.data(),v.size(),nullptr,px),"decode");
 for(auto p:px)check(p==0x88332211u,"SR nibbles preserved");
 // The second triangle has opposite strip winding and a new last-vertex light vector.
 for(bool gouraud:{false,true}){DisplayList d;u32 h[8]={0x8200000cu|(gouraud?2u:0),0,0,4u<<27};d.feed(h);
 for(unsigned i=0;i<4;i++){u32 w[8]={0xe0000000u|(i==3?0x10000000u:0),std::bit_cast<u32>(float(i)),0,0x3f800000,0,0,0xff000000u+i,0x01000000u+i};d.feed(w);}auto&f=d.frame();check(f.polygon_count()==2,"2 triangles");check(f.vertices.size()==6,"6 vertices");if(f.vertices.size()!=6)continue;
 const int expected[6]={0,1,2,2,1,3};for(unsigned j=0;j<6;j++){auto&v=f.vertices[j];check(v.x==expected[j],"position/winding");check(v.offset==0x01000000u+(j<3?2:3),"last vertex coefficients");check(v.base==0xff000000u+(gouraud?expected[j]:(j<3?2:3)),"flat/gouraud base");}}
 printf("%u assertions, %u failures\n",n,fail);return fail!=0;}
