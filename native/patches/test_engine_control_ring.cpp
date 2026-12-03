// Build from source root with:
// g++ -std=c++20 -Ivendor/dream-recomp/runtime/include patches/test_engine_control_ring.cpp vendor/dream-recomp/runtime/src/sh4/abi_bare.cpp -o flow-test
// RAY2DREAM_TRACE_CONTROL=1 ./flow-test (stderr: 64 rows, cycles 17..80).
#include "dream/runtime/memory.h"
#include "dream/runtime/sh4/ctx.h"
#include <cassert>
namespace dream::sh4 {void ray2dream_engine_flow(Ctx&,::dream::Memory&,std::uint32_t,std::uint32_t);}
int main(){dream::BareMemory m; dream::sh4::Ctx c{}; m.write8(0x8c123b08,9);for(unsigned i=0;i<80;++i){c.cycles=i;c.r[0]=i;dream::sh4::ray2dream_engine_flow(c,m,0x0c01096e,0);}c.cycles=80;dream::sh4::ray2dream_engine_flow(c,m,0x0c013752,0);assert(c.cycles==80 && m.read8(0x8c123b08)==9);}
