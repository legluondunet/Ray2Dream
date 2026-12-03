#include "dream/render/presentation_aspect.h"
#include <cassert>
#include <cmath>
#include <initializer_list>
#include <cstdio>
int main() {
    unsigned n=0;
    auto check=[&](unsigned sw,unsigned sh,unsigned dw,unsigned dh,float a,float ew,float eh) {
        const auto fit=dream::render::fit_presentation(sw,sh,dw,dh,a);
        assert(std::fabs(fit.x*dw-ew)<.001f);
        assert(std::fabs(fit.y*dh-eh)<.001f);
        assert(fit.x>0 && fit.x<=1 && fit.y>0 && fit.y<=1);
        ++n;
    };
    for (unsigned scale: {1u,2u}) {
        const unsigned sw=640*scale, sh=480*scale;
        check(sw,sh,1920,1080,0,1440,1080);
        check(sw,sh,1920,1080,16.f/9,1920,1080);
        check(sw,sh,1920,1200,0,1600,1200);
        check(sw,sh,1920,1200,16.f/9,1920,1080);
        check(sw,sh,2560,1080,16.f/9,1920,1080);
        check(sw,sh,800,600,0,800,600);
        check(sw,sh,800,600,16.f/9,800,450);
    }
    check(720,480,1920,1080,0,1620,1080); // original aspect of atypical framebuffer unchanged
    std::printf("Presentation aspect: %u/%u cases passed\n", n,n);
}
