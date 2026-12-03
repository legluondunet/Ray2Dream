// Bounded experimental intensity-volume evaluator. The TA stream is the source of
// geometry; parameter-selection volumes and unsupported cull/clip modes stay disabled.
#pragma once
#include "dream/render/display_list.h"
#include <array>
#include <algorithm>
#include <cmath>
#include <limits>
namespace dream::render {
constexpr unsigned kShadowTriangles=256, kShadowGroups=32;
struct alignas(16) ShadowUniform {
    // count, scale, guest pixel width / host width, guest pixel height / host height
    std::array<float,4> params{};
    std::array<float,4> origin{};
    // pairs of vec4: first/count/list/operation, min x/y/max x/y
    std::array<std::array<float,4>,kShadowGroups*2> groups{};
    // three vec4s per triangle, one position in each.
    std::array<std::array<float,4>,kShadowTriangles*3> triangles{};
};
static_assert(sizeof(ShadowUniform)==13344);
inline bool intensity_shadow_mode(std::uint32_t reg) {return (reg & 0x100u)!=0;}
inline float intensity_shadow_scale(std::uint32_t reg) {return float(reg&255u)/256.f;}
inline bool prepare_shadows(const Frame& frame,std::uint32_t reg,ShadowUniform& u) {
    u={};
    if(frame.modifiers.empty())return true;
    if(!intensity_shadow_mode(reg)||frame.modifiers.size()>kShadowTriangles)return false;
    unsigned begin=0, groups=0;
    unsigned list=frame.modifiers.front().list;
    float l=std::numeric_limits<float>::max(),t=l,r=-l,b=-l;
    for(unsigned i=0;i<frame.modifiers.size();++i) {
        const auto& m=frame.modifiers[i];const unsigned op=m.isp>>29;
        // Only ordinary uncullled, unclipped volumes; require explicit terminal header.
        if((m.list!=1&&m.list!=3)||m.list!=list||((m.isp>>27)&3u)!=0||m.tile_clip!=0||
            (m.last ? (op!=1&&op!=2) : op!=0))return false;
        for(unsigned j=0;j<3;++j) {
            if(!std::isfinite(m.x[j])||!std::isfinite(m.y[j])||!std::isfinite(m.z[j]))return false;
            u.triangles[3*i+j]={m.x[j],m.y[j],m.z[j],0};
            l=std::min(l,m.x[j]);t=std::min(t,m.y[j]);r=std::max(r,m.x[j]);b=std::max(b,m.y[j]);
        }
        if(!m.last)continue;
        if(groups>=kShadowGroups)return false;
        u.groups[2*groups]={float(begin),float(i+1-begin),float(list),float(op)};
        u.groups[2*groups+1]={l,t,r,b};++groups;begin=i+1;
        l=t=std::numeric_limits<float>::max();r=b=-l;
        if(begin<frame.modifiers.size())list=frame.modifiers[begin].list;
    }
    if(begin!=frame.modifiers.size())return false;
    u.params[0]=float(groups);u.params[1]=intensity_shadow_scale(reg);return true;
}
// CPU reference of the triangle coverage and Boolean volume composition used in GLSL.
inline bool shadow_at(const ShadowUniform& u,unsigned list,float x,float y,float depth) {
    using V=std::array<float,4>;
    auto edge=[](const V& a,const V& b,float x,float y){return (b[0]-a[0])*(y-a[1])-(b[1]-a[1])*(x-a[0]);};
    auto inside=[](float e,const V& a,const V& b){return e>0||(e==0&&(b[1]<a[1]||(b[1]==a[1]&&b[0]>a[0])));};
    bool result=false;
    for(unsigned g=0;g<unsigned(u.params[0]);++g) {
        auto meta=u.groups[g*2],bounds=u.groups[g*2+1];
        if(unsigned(meta[2])!=list||x<bounds[0]||y<bounds[1]||x>bounds[2]||y>bounds[3])continue;
        bool parity=false;
        for(unsigned i=unsigned(meta[0]);i<unsigned(meta[0]+meta[1]);++i) {
            auto a=u.triangles[3*i],b=u.triangles[3*i+1],c=u.triangles[3*i+2];
            float area=edge(a,b,c[0],c[1]);if(area==0)continue;
            if(area<0){std::swap(b,c);area=-area;}
            float ea=edge(b,c,x,y),eb=edge(c,a,x,y),ec=edge(a,b,x,y);
            if(inside(ea,b,c)&&inside(eb,c,a)&&inside(ec,a,b)&&
               (ea*a[2]+eb*b[2]+ec*c[2])/area>depth)parity=!parity;
        }
        if(unsigned(meta[3])==1)result=result||parity;else result=result&&!parity;
    }
    return result;
}
}
