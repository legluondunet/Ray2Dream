#include "dream/render/shadow_volume.h"
#include <fstream>
#include <iterator>
#include <cstring>
#include <cstdio>
#include <vector>
using namespace dream::render;
static unsigned long long examined=0,rejected=0,checks=0,mismatches=0,skipped=0,skipped_triangles=0;
static bool bounded(const ShadowUniform& u,unsigned list,float x,float y,float depth) {
 using V=std::array<float,4>;
 auto edge=[](const V& a,const V& b,float x,float y){return (b[0]-a[0])*(y-a[1])-(b[1]-a[1])*(x-a[0]);};
 auto inside=[](float e,const V& a,const V& b){return e>0||(e==0&&(b[1]<a[1]||(b[1]==a[1]&&b[0]>a[0])));};
 bool result=false;
 for(unsigned g=0;g<unsigned(u.params[0]);++g){
  auto meta=u.groups[g*2],bounds=u.groups[g*2+1];
  if(unsigned(meta[2])!=list||x<bounds[0]||y<bounds[1]||x>bounds[2]||y>bounds[3])continue;
  if ((unsigned(meta[3])==1 && result) || (unsigned(meta[3])==2 && !result)) {++skipped;skipped_triangles+=unsigned(meta[1]);continue;}
  bool parity=false;
  for(unsigned i=unsigned(meta[0]);i<unsigned(meta[0]+meta[1]);++i){
   auto a=u.triangles[3*i],b=u.triangles[3*i+1],c=u.triangles[3*i+2];++examined;
   if(x<std::min({a[0],b[0],c[0]})-1||x>std::max({a[0],b[0],c[0]})+1||y<std::min({a[1],b[1],c[1]})-1||y>std::max({a[1],b[1],c[1]})+1){++rejected;continue;}
   float area=edge(a,b,c[0],c[1]);if(area==0)continue;
   if(area<0){std::swap(b,c);area=-area;}
   float ea=edge(b,c,x,y),eb=edge(c,a,x,y),ec=edge(a,b,x,y);
   if(inside(ea,b,c)&&inside(eb,c,a)&&inside(ec,a,b)&&(ea*a[2]+eb*b[2]+ec*c[2])/area>depth)parity=!parity;
  }
  if(unsigned(meta[3])==1)result=result||parity;else result=result&&!parity;
 }
 return result;
}
int main(int argc,char**argv){unsigned captures=0;for(int i=1;i<argc;++i){
 std::ifstream s(argv[i],std::ios::binary|std::ios::ate);if(!s||s.tellg()<=0)return 2;size_t n=s.tellg()/4;s.seekg(0);std::vector<uint32_t>w(n);s.read((char*)w.data(),n*4);DisplayList d;d.feed_stream(w.data(),n);const auto&f=d.frame(); ShadowUniform u;
 if(f.modifiers.empty()){printf("%s: no modifier triangles\n",argv[i]);continue;}if(!prepare_shadows(f,0x19b,u)){printf("unsupported %s\n",argv[i]);return 3;}
 ++captures;auto ex0=examined,r0=rejected,c0=checks,m0=mismatches;
 float depths[]={0.f,.0001f,.001f,.01f,.1f,1.f};
 for(unsigned list:{1u,3u})for(float depth:depths)for(int y=0;y<480;y+=2)for(int x=0;x<640;x+=2){++checks;mismatches+=shadow_at(u,list,x+.5f,y+.5f,depth)!=bounded(u,list,x+.5f,y+.5f,depth);}
 printf("%s: %zu triangles, %llu samples, %llu differences, %llu/%llu early rejects\n",argv[i],f.modifiers.size(),checks-c0,mismatches-m0,rejected-r0,examined-ex0);
 }printf("%u nonempty captures, %llu comparisons, %llu differences, %llu/%llu early rejects (%.2f%%)\n",captures,checks,mismatches,rejected,examined,examined?100.*rejected/examined:0.);printf("short-circuited %llu groups, %llu triangles (%.2f%% of group-eligible triangle checks)\n",skipped,skipped_triangles,100.*skipped_triangles/(examined+skipped_triangles));return !captures||mismatches?1:0;}
