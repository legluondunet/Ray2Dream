#include "presentation_gate.hpp"
#include <cassert>
#include <cstdio>
int main(){
 using namespace ray2dream;
 PresentationGate gate;
 PresentationState a{1,1,0,0x4aa000,640,480,true,false,false};
 assert(!gate.reuse(a,false));gate.accept(a);assert(gate.reuse(a,false));
 assert(!gate.reuse(a,true));
 auto b=a;b.render_serial++;assert(!gate.reuse(b,false));
 b=a;b.address=0xaa000;assert(!gate.reuse(b,false));
 b=a;b.redraw_epoch++;assert(!gate.reuse(b,false));
 b=a;b.width=1280;assert(!gate.reuse(b,false));
 b=a;b.renderer=false;gate.accept(b);assert(!gate.reuse(b,false));
 b=a;b.menu=true;gate.accept(b);assert(!gate.reuse(b,false));assert(!gate.reuse(a,false));
 b=a;b.fps=true;b.overlay_revision=1;gate.accept(b);assert(gate.reuse(b,false));b.overlay_revision++;assert(!gate.reuse(b,false));
 assert(!gate.reuse(a,false));gate.invalidate();assert(!gate.reuse(b,false));
 std::puts("14 presentation gate assertions passed");
}
