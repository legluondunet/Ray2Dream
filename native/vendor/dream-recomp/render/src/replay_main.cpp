// Ray2Dream: synchronized TA/VRAM/register replay, no game execution required.
#include "dream/render/background.h"
#include "dream/render/display_list.h"
#include "dream/render/region_sort.h"
#include "dream/render/vk/offscreen.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
using namespace dream::render;
using namespace dream::render::vk;

// Keep input bounded and check exact read; all captures come from the native diagnostic launcher.
template<class T> bool read_file(const std::string& path,std::vector<T>& data,size_t limit,size_t exact=0){
    std::ifstream f(path,std::ios::binary|std::ios::ate); if(!f)return false;
    auto n=f.tellg(); if(n<=0||static_cast<unsigned long long>(n)>limit||static_cast<size_t>(n)%sizeof(T)||(exact&&static_cast<size_t>(n)!=exact))return false;
    data.resize(static_cast<size_t>(n)/sizeof(T)); f.seekg(0);
    return bool(f.read(reinterpret_cast<char*>(data.data()),n));
}
int main(int argc,char**argv){
    if(argc==2 && std::strcmp(argv[1],"--help")==0){std::puts("Usage: Ray2DreamReplay CAPTURE_STEM OUTPUT.ppm [iterations 1..100] [scale 1|2]");return 0;}
    if(argc<3||argc>5){std::fprintf(stderr,"Usage: Ray2DreamReplay CAPTURE_STEM OUTPUT.ppm [iterations 1..100] [scale 1|2]\n");return 2;}
    int iterations=20;
    if(argc>=4){try{size_t n=0;iterations=std::stoi(argv[3],&n);if(n!=std::strlen(argv[3])||iterations<1||iterations>100)return 2;}catch(...){return 2;}}
    unsigned scale=1;
    if(argc==5){if(std::strcmp(argv[4],"2")==0)scale=2;else if(std::strcmp(argv[4],"1")!=0)return 2;}
    const unsigned W=640*scale,H=480*scale;
    std::printf("Replay resolution: %ux%u\n",W,H);
    std::string stem=argv[1];
    std::vector<uint32_t> stream,regs; std::vector<uint8_t> vram;
    if(!read_file(stem+".ta",stream,16*1024*1024)||stream.size()%8||!read_file(stem+".vram",vram,0x800000,0x800000)||!read_file(stem+".vram.regs",regs,0x2000,0x2000)){
        std::fprintf(stderr,"Invalid capture: expected aligned TA stream, 8 MiB VRAM, 8192-byte registers\n");return 2;
    }
    DisplayList decoder;decoder.feed_stream(stream.data(),stream.size());
    const bool bg=add_background(decoder.frame(),regs.data(),vram.data(),vram.size());
    const auto& frame=decoder.frame();
    if(frame.vertices.empty()){std::fprintf(stderr,"Capture has no drawable vertices\n");return 2;}
    FrameGeometry geom{};geom.alpha_ref=float(regs[0x11c/4]&255u)/255.f;
    describe_fog(regs.data(),geom.fog);geom.fog_enabled=true;geom.shadows_enabled=true;geom.shadow_register=regs[0x74/4];
    geom.sort_mode=region_sort(regs.data(),vram.data(),vram.size());
    std::printf("capture polygons=%zu vertices=%zu shadow_triangles=%zu background=%d sort=%u\n",frame.polygon_count(),frame.vertices.size(),frame.modifiers.size(),int(bg),unsigned(geom.sort_mode));
    Context ctx;if(!ctx.create({},false)){std::fprintf(stderr,"Vulkan context: %s\n",ctx.error().c_str());return 3;}
    if(!ctx.caps().fragment_stores_and_atomics||!ctx.caps().geometry_shader){std::fprintf(stderr,"GPU lacks required OIT features\n");return 3;}
    std::printf("GPU: %s\n",ctx.caps().device_name.c_str());
    Offscreen off;Renderer renderer;
    if(!off.create(ctx,W,H,true)||!renderer.create(ctx,off.render_pass(),true,off.extent())){std::fprintf(stderr,"Create: %s %s\n",off.error().c_str(),renderer.error().c_str());return 3;}
    renderer.set_memory(vram.data(),vram.size(),regs.data()+0x1000/4,static_cast<PaletteFormat>(regs[0x108/4]&3u));
    const auto render=[&](){if(!off.render(renderer,frame,geom)){std::fprintf(stderr,"Render: %s %s\n",off.error().c_str(),renderer.error().c_str());return false;}return off.pixels()!=nullptr;};
    for(int i=0;i<5;++i)if(!render())return 4;
    std::vector<uint32_t> reference(off.pixels(),off.pixels()+W*H);std::vector<double> times;unsigned nondeterministic=0;
    for(int i=0;i<iterations;++i){auto start=std::chrono::steady_clock::now();if(!render())return 4;
        times.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
        if(!std::equal(reference.begin(),reference.end(),off.pixels()))++nondeterministic;
    }
    std::sort(times.begin(),times.end());double sum=0;for(auto t:times)sum+=t;
    const double median=(times[(times.size()-1)/2]+times[times.size()/2])/2;
    std::printf("iterations=%d mean_ms=%.4f median_ms=%.4f min_ms=%.4f max_ms=%.4f nondeterministic=%u fallback=%llu\n",iterations,sum/iterations,median,times.front(),times.back(),nondeterministic,static_cast<unsigned long long>(renderer.oit_fallbacks));
    std::ofstream out(argv[2],std::ios::binary);out<<"P6\n"<<W<<" "<<H<<"\n255\n";
    std::vector<unsigned char> rgb(W*H*3);for(size_t i=0;i<reference.size();++i){auto p=reference[i];rgb[3*i]=static_cast<unsigned char>(p);rgb[3*i+1]=static_cast<unsigned char>(p>>8);rgb[3*i+2]=static_cast<unsigned char>(p>>16);}
    out.write(reinterpret_cast<const char*>(rgb.data()),static_cast<std::streamsize>(rgb.size()));if(!out)return 5;
    return nondeterministic?6:0;
}
