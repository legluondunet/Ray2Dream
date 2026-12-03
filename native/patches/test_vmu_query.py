#!/usr/bin/env python3
"""Exercise the translated VMU query at its actual post-selection resume label.
Pass the locally generated western translation; no original game code is shipped.
Only unrelated VMU SDK operations are stubbed; actual failing table arithmetic runs.
"""
import pathlib, re, subprocess, sys, tempfile
from split_generated import instrument_engine_flow
src=pathlib.Path(sys.argv[1]).read_text()
root=pathlib.Path(__file__).resolve().parents[1]
inc=root/'vendor/dream-recomp/runtime/include'
def extract(addr):
    start=src.index('// fn_'+addr+': guest ')
    end=src.index('\n// fn_',start+1)
    return src[start:end]
base=extract('0c06ba0e')
fixed=instrument_engine_flow(base, True)
assert fixed.count('if (c.r[0] >= 8u) goto L_0c06bad6;')==1
prefix=r'''
#include <cstdio>
#include <stdexcept>
#include <limits>
#include "dream/runtime/memory.h"
#include "dream/runtime/sh4/abi.h"
#include "dream/runtime/sh4/ctx.h"
#include "dream/runtime/sh4/ops.h"
namespace dream::gen { using namespace dream::sh4; using dream::Memory;
void fn_0c0da108(Ctx&, Memory&);
void fn_0c0e6434(Ctx&, Memory&);
void fn_0c067440(Ctx&, Memory&);
void fn_0c04c84a(Ctx&, Memory&) { throw std::logic_error("unexpected branch"); }
void fn_0c05cdf8(Ctx& c, Memory& m) { c.r[0]=m.read32(0x8c2d20ccu); }
void fn_0c0678e0(Ctx& c, Memory&) { c.r[0]=1; }
}
namespace dream::sh4 {
void deliver_irq(Ctx&, Memory&) { throw std::logic_error("unexpected irq"); }
[[noreturn]] void nonlocal_return(Ctx&, Memory&, std::uint32_t) { throw std::logic_error("unexpected return"); }
void resume_miss(Ctx&, Memory&, std::uint32_t) { throw std::logic_error("unexpected resume"); }
void call_indirect(Ctx& c, Memory& m, std::uint32_t target) {
 if(target==0x8c0da108u) { dream::gen::fn_0c0da108(c,m); return; }
 if(target==0x8c0e7edau) { c.r[0]=0; return; }
 throw std::logic_error("unexpected indirect call");
}
}
namespace dream::gen { using namespace dream::sh4; using dream::Memory;
'''
suffix=r'''
}
int main() {
 using namespace dream; using namespace dream::sh4;
 for (auto index: {0u,1u,2u,3u,4u,5u,6u,7u,0xfffffffeu,0xffffffffu,8u}) {
  for (auto busy: {0u,1u}) {
   BareMemory m; Ctx c{}; c.next_event=std::numeric_limits<decltype(c.next_event)>::max();
   c.r[0]=index; c.r[12]=0; c.r[14]=0x8c200000; c.r[15]=0x8c00f000; c.pr=0x0c000200;
   m.write32(0x8c0c75dcu,1);
   for(unsigned j=0;j<8;++j){m.write32(0x8c0bb6e8u+j*4,j);m.write32(0x8c2f0a24u+128*j+4,busy);}
   m.write32(0x8c0bb6e0u,0x6a624f70u); m.write32(0x8c0bb6e4u,0x0000632eu); m.write32(0x8c0bb708u,0x625f6d76u);
   m.write32(c.r[15],0x1234); m.write32(c.r[15]+8,0x0c000200);
   try {dream::gen::fn_0c06ba0e__resume(c,m,0x0c06bab2u);std::printf("%08x %u result=%u type=%u return=%x sp=%x\n",index,busy,m.read32(0x8c200000),m.read32(0x8c20000c),c.r[0],c.r[15]);}
   catch(const std::out_of_range& e){std::printf("%08x %u invalid %s\n",index,busy,e.what());}
  }
 }
}
'''
common='\n'.join(extract(a) for a in ('0c0e6434','0c0da108','0c067440'))
outputs=[]
with tempfile.TemporaryDirectory() as d:
    for name,body in [('before',base),('after',fixed)]:
        cpp=pathlib.Path(d)/(name+'.cpp'); exe=cpp.with_suffix('')
        cpp.write_text(prefix+common+'\n'+body+suffix)
        subprocess.run(['g++','-std=c++20','-O1','-I'+str(inc),str(cpp),'-o',str(exe)],check=True)
        out=subprocess.check_output([str(exe)],text=True).splitlines(); outputs.append(out)
        print(name+':\n'+'\n'.join(out))
assert outputs[0][:16]==outputs[1][:16], 'valid indices changed'
assert all('invalid' in x for x in outputs[0][16:18]), 'original -2 fault not reproduced'
assert all('result=0 type=6 return=1234 sp=8c00f024' in x for x in outputs[1][16:]), 'invalid index did not return existing false result'
print('PASS: 16 valid cases unchanged; 6 invalid-index cases return false; original -2 failure reproduced.')
