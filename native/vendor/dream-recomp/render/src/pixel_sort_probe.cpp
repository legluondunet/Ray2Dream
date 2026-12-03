// Synthetic OIT GPU smoke test. No guest code or assets required.
#include "dream/render/vk/context.h"
#include "dream/render/vk/offscreen.h"
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <array>
#include <algorithm>
#include <cmath>
using namespace dream::render;
using namespace dream::render::vk;
constexpr unsigned W=64,H=48;
static void quad(Frame& f, ListType list, float l,float t,float r,float b,float zl,float zr,std::uint32_t argb) {
    Polygon p{};p.first=static_cast<std::uint32_t>(f.vertices.size());p.count=4;
    p.isp=4u<<29; // GREATER, no culling
    if(list==ListType::Translucent) { p.isp|=1u<<26;p.tsp=(4u<<29)|(5u<<26)|(1u<<20); }
    f.vertices.insert(f.vertices.end(),{{l,t,zl,0,0,argb,0},{r,t,zr,0,0,argb,0},{l,b,zl,0,0,argb,0},{r,b,zr,0,0,argb,0}});
    f.lists[static_cast<unsigned>(list)].push_back(p);
}
static bool colour(const Offscreen& off,unsigned x,unsigned y,int r,int g,int b,const char* name) {
    auto c=off.pixels()[y*off.width()+x];int a=c&255,bb=(c>>8)&255,cc=(c>>16)&255;
    bool ok=std::abs(a-r)<=3 && std::abs(bb-g)<=3 && std::abs(cc-b)<=3;
    std::printf("%s: %s RGB=(%d,%d,%d), expected (%d,%d,%d)\n",name,ok?"PASS":"FAIL",a,bb,cc,r,g,b);return ok;
}
int main() {
    Context ctx;
    if(!ctx.create({},false)){std::fprintf(stderr,"Vulkan context: %s\n",ctx.error().c_str());return 2;}
    std::printf("GPU: %s\n",ctx.caps().device_name.c_str());
    if(!ctx.caps().fragment_stores_and_atomics||!ctx.caps().geometry_shader){std::fprintf(stderr,"Required OIT features unavailable\n");return 77;}
    Offscreen off; Renderer renderer;
    if(!off.create(ctx,W,H,true)||!renderer.create(ctx,off.render_pass(),true,off.extent())){std::fprintf(stderr,"Create: %s %s\n",off.error().c_str(),renderer.error().c_str());return 3;}
    FrameGeometry geom{};geom.width=W;geom.height=H;geom.sort_mode=RegionSort::Auto;
    Frame f;bool ok=true;
    quad(f,ListType::Opaque,24,16,40,32,1.0f,1.0f,0xff00ff00);
    quad(f,ListType::Translucent,0,0,W,H,.8f,.2f,0x80ff0000);
    quad(f,ListType::Translucent,0,0,W,H,.2f,.8f,0x800000ff);
    if(!off.render(renderer,f,geom)){std::fprintf(stderr,"Render: %s %s\n",off.error().c_str(),renderer.error().c_str());return 4;}
    ok &= colour(off,8,12,128,0,64,"crossing left: red in front");
    ok &= colour(off,56,12,64,0,128,"crossing right: blue in front");
    ok &= colour(off,30,20,0,255,0,"opaque occluder in front");
    ok &= renderer.oit_fallbacks==0;
    f.clear();quad(f,ListType::Translucent,0,0,W,H,.5f,.5f,0x80ff0000);quad(f,ListType::Translucent,0,0,W,H,.5f,.5f,0x800000ff);
    if(!off.render(renderer,f,geom))return 5;
    ok &= colour(off,8,12,64,0,128,"equal depth: submission-order tie");
    // A pre-sorted list intentionally draws the last submitted surface in front regardless of depth.
    f.clear();quad(f,ListType::Translucent,0,0,W,H,.8f,.8f,0x80ff0000);quad(f,ListType::Translucent,0,0,W,H,.2f,.2f,0x800000ff);
    geom.sort_mode=RegionSort::PreSort;
    if(!off.render(renderer,f,geom))return 6;
    ok &= colour(off,8,12,64,0,128,"pre-sort preserves submission order");
    // More than K fragments at one pixel must trigger a complete legacy redraw.
    geom.sort_mode=RegionSort::Auto;f.clear();for(int i=0;i<17;++i)quad(f,ListType::Translucent,0,0,W,H,.1f+.01f*i,.1f+.01f*i,0x80ff0000);
    if(!off.render(renderer,f,geom))return 7;
    bool overflow=renderer.oit_fallbacks==1;std::printf("overflow fallback: %s (%llu)\n",overflow?"PASS":"FAIL",static_cast<unsigned long long>(renderer.oit_fallbacks));ok &= overflow;
    ok &= colour(off,8,12,255,0,0,"overflow redraw retained all red layers");
    if(!std::getenv("RAY2DREAM_SKIP_SHADOW_PROBE")) {
        // A planar inclusion volume in front of a receiver, with an exclusion cutout.
        const auto volume=[&](float x,float y,float z,float w,unsigned list,unsigned op) {
            ModifierTriangle m{};m.list=list;m.last=op!=0;m.isp=op<<29;
            m.x[0]=x;m.y[0]=y;m.x[1]=x+w;m.y[1]=y;m.x[2]=x;m.y[2]=y+w;
            m.z[0]=m.z[1]=m.z[2]=z;f.modifiers.push_back(m);
        };
        geom.shadows_enabled=true;geom.shadow_register=0x180;
        f.clear();quad(f,ListType::Opaque,0,0,W,H,.5f,.5f,0xffffffff);
        f.lists[0].back().pcw|=0x80;
        quad(f,ListType::Opaque,12,4,20,12,.9f,.9f,0xffff0000);
        f.lists[0].back().pcw|=0x80; // in front of modifier, must remain bright
        quad(f,ListType::Opaque,4,16,12,24,.55f,.55f,0xff00ff00); // nonreceiver
        volume(0,0,.8f,40,1,1);volume(2,2,.8f,6,1,2);
        if(!off.render(renderer,f,geom))return 8;
        ok &= colour(off,10,14,128,128,128,"shadow: opaque receiver");
        ok &= colour(off,3,3,255,255,255,"shadow: exclusion cutout");
        ok &= colour(off,52,30,255,255,255,"shadow: outside volume");
        ok &= colour(off,16,8,255,0,0,"shadow: nearer geometry unchanged");
        ok &= colour(off,8,20,0,255,0,"shadow: nonreceiver unchanged");
        f.clear();quad(f,ListType::Translucent,0,0,W,H,.5f,.5f,0x80ff0000);
        f.lists[2].back().pcw|=0x80;
        volume(0,0,.8f,40,3,1);
        if(!off.render(renderer,f,geom))return 9;
        ok &= colour(off,10,14,64,0,0,"shadow: translucent receiver");
        ok &= colour(off,52,30,128,0,0,"shadow: translucent outside");
        f.modifiers[0].list=1;
        if(!off.render(renderer,f,geom))return 10;
        ok &= colour(off,10,14,128,0,0,"shadow: opaque modifier does not shade translucent list");
        geom.shadows_enabled=false;
        if(!off.render(renderer,f,geom))return 11;
        ok &= colour(off,10,14,128,0,0,"shadow: disabled comparison");
    }
    // Uniform S=255,R=0: sin(S*pi/2)=1, cos(S*pi/2)=0. K2=128 gives
    // half alpha. Black bump overlay should darken white, not paint it purple.
    std::array<std::uint8_t,128> bump_vram{};
    for (unsigned i=0;i<bump_vram.size();i+=2) bump_vram[i+1]=0xff;
    renderer.set_memory(bump_vram.data(),bump_vram.size(),nullptr,PaletteFormat::Argb1555);
    geom.shadows_enabled=false;
    auto bump_quad=[&](ListType list, std::uint32_t base, std::uint32_t coeff) {
        quad(f,list,0,0,W,H,.8f,.8f,base);
        auto& p=f.lists[static_cast<unsigned>(list)].back();
        p.pcw=0xcu; p.tcw=4u<<27;
        p.tsp|=(3u<<6)|(1u<<19)|(2u<<22); // ignore-alpha must not affect bump alpha
        for(unsigned j=p.first;j<p.first+p.count;++j) f.vertices[j].offset=coeff;
    };
    for (auto sort:{RegionSort::Auto,RegionSort::PreSort}) {
        geom.sort_mode=sort;f.clear();quad(f,ListType::Opaque,0,0,W,H,.5f,.5f,0xffffffff);
        bump_quad(ListType::Translucent,0xff000000,0x00800000);
        if(!off.render(renderer,f,geom))return 12;
        ok &= colour(off,8,12,127,127,127,sort==RegionSort::Auto?"bump: OIT alpha":"bump: legacy alpha");
    }
    // Exercise the same idle/destroy/recreate/rebind path used by live resizing.
    // Alternate aspect ratios and shrink again while retaining pipelines and textures.
    geom.sort_mode=RegionSort::Auto;geom.shadows_enabled=false;
    f.clear();quad(f,ListType::Opaque,24,16,40,32,1.0f,1.0f,0xff00ff00);
    quad(f,ListType::Translucent,0,0,W,H,.8f,.2f,0x80ff0000);
    quad(f,ListType::Translucent,0,0,W,H,.2f,.8f,0x800000ff);
    const auto previous_fallbacks=renderer.oit_fallbacks;
    for (auto extent: {VkExtent2D{80,60},VkExtent2D{160,90},VkExtent2D{W,H}}) {
        if(vkDeviceWaitIdle(ctx.device())!=VK_SUCCESS)return 13;
        off.destroy();
        if(!off.create(ctx,extent.width,extent.height,true)||
           !renderer.rebind_target(off.render_pass(),off.extent())||!off.render(renderer,f,geom)) {
            std::fprintf(stderr,"Resize %ux%u: %s %s\n",extent.width,extent.height,off.error().c_str(),renderer.error().c_str());return 14;
        }
        char label[80];
        std::snprintf(label,sizeof label,"resize %ux%u left",extent.width,extent.height);
        ok &= colour(off,extent.width/8,extent.height/4,128,0,64,label);
        std::snprintf(label,sizeof label,"resize %ux%u right",extent.width,extent.height);
        ok &= colour(off,7*extent.width/8,extent.height/4,64,0,128,label);
        std::snprintf(label,sizeof label,"resize %ux%u opaque",extent.width,extent.height);
        ok &= colour(off,extent.width/2,extent.height/2,0,255,0,label);
    }
    ok &= renderer.oit_fallbacks==previous_fallbacks;
    // All 64 source/destination blending combinations with nontrivial colours.
    const std::array<float,4> src={96/255.f,160/255.f,64/255.f,128/255.f};
    const std::array<float,4> dst={64/255.f,128/255.f,192/255.f,1.f};
    auto factor=[&](unsigned mode,unsigned channel,bool source) {
        switch(mode) {
        case 0:return 0.f; case 1:return 1.f;
        case 2:return source?dst[channel]:src[channel];
        case 3:return 1.f-(source?dst[channel]:src[channel]);
        case 4:return src[3];case 5:return 1.f-src[3];
        case 6:return dst[3];default:return 1.f-dst[3];
        }
    };
    for(unsigned a=0;a<8;++a)for(unsigned b=0;b<8;++b) {
        f.clear();quad(f,ListType::Opaque,0,0,W,H,.2f,.2f,0xff4080c0);
        quad(f,ListType::Translucent,0,0,W,H,.8f,.8f,0x8060a040);
        f.lists[2].back().tsp=(a<<29)|(b<<26)|(1u<<20);
        if(!off.render(renderer,f,geom))return 15;
        std::array<int,3> expected{};
        for(unsigned c=0;c<3;++c)expected[c]=int(std::lround(255.f*std::clamp(src[c]*factor(a,c,true)+dst[c]*factor(b,c,false),0.f,1.f)));
        char label[80];std::snprintf(label,sizeof label,"packed blend src=%u dst=%u",a,b);
        ok &= colour(off,8,12,expected[0],expected[1],expected[2],label);
    }
    for(bool reverse:{false,true}) {
        f.clear();
        auto opaque_red=[&](){quad(f,ListType::Translucent,0,0,W,H,.5f,.5f,0xffff0000);f.lists[2].back().tsp=(1u<<29)|(1u<<20);};
        auto half_blue=[&](){quad(f,ListType::Translucent,0,0,W,H,.5f,.5f,0x800000ff);};
        if(reverse){half_blue();opaque_red();}else{opaque_red();half_blue();}
        if(!off.render(renderer,f,geom))return 16;
        ok &= colour(off,8,12,reverse?255:127,0,reverse?0:128,reverse?"packed tie: overwrite last":"packed tie: blend last");
    }
    f.clear();for(int i=0;i<16;++i)quad(f,ListType::Translucent,0,0,W,H,.1f+.01f*i,.1f+.01f*i,0x80ff0000);
    auto before_capacity=renderer.oit_fallbacks;
    if(!off.render(renderer,f,geom))return 17;
    bool capacity=renderer.oit_fallbacks==before_capacity;
    std::printf("packed capacity 16 layers: %s\n",capacity?"PASS":"FAIL");ok &= capacity;
    std::printf("Pixel sort GPU probe: %s\n",ok?"PASS":"FAIL");return ok?0:1;
}
