#include "dream/render/render_resolution.h"
#include "dream/render/presentation_aspect.h"
#include <cassert>
#include <cmath>
#include <cstdio>
using namespace dream::render;
int main() {
    unsigned n=0;
    auto check=[&](bool v){assert(v);++n;};
    const auto lo=render_size(1,false), hd=render_size(2,false), fhd=render_size(2,true);
    check(lo.width==640 && lo.height==480);
    check(hd.width==1280 && hd.height==960);
    check(fhd.width==1920 && fhd.height==1080);
    check(oit_fragment_bytes(640,480)==58982400);
    check(oit_fragment_bytes(1280,960)==235929600);
    check(oit_fragment_bytes(1920,1080)==398131200);
    check(oit_extent_supported(1920,1080,398131200));
    check(!oit_extent_supported(1920,1080,398131199));
    check(!oit_extent_supported(1921,1080,UINT64_MAX));
    check(!oit_extent_supported(1920,1081,UINT64_MAX));
    check(!oit_extent_supported(0,1080,UINT64_MAX));
    check(!oit_extent_supported(UINT32_MAX,UINT32_MAX,UINT64_MAX));
    check(output_aspect(false,false,false)==0);
    check(output_aspect(true,false,false)==16.f/9);
    check(output_aspect(false,false,true)==4.f/3);
    check(output_aspect(true,true,true)==4.f/3);
    const auto a=fit_presentation(1920,1080,1920,1080,output_aspect(false,false,true));
    const auto b=fit_presentation(1920,1080,1920,1080,output_aspect(true,false,true));
    const auto c=fit_presentation(1920,1080,2560,1440,output_aspect(true,false,true));
    check(std::fabs(a.x*1920-1440)<.001f && a.y==1);
    check(b.x==1 && b.y==1);
    check(c.x==1 && c.y==1);
    std::printf("Render resolution: %u/%u checks passed\n",n,n);
}
