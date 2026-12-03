#include "dream/translator/emit.h"
#include <iostream>
int main(){
 using namespace dream::translator;
 Image i; i.base=0x0c010000; i.bytes.resize(0x24);
 auto put=[&](unsigned off,unsigned op){i.bytes[off]=op&255;i.bytes[off+1]=op>>8;};
 put(0,0xe001); // mov #1,r0
 put(2,0xb00d); // bsr 0x0c010020
 put(4,0x0009); // nop
 put(6,0x7002); // add #2,r0 (call continuation)
 put(8,0x000b); put(10,0x0009); // rts;nop
 put(32,0x000b); put(34,0x0009);
 std::cout << emit_unit(i,{{i.base,i.base+12,"caller"},{i.base+32,i.base+36,"callee"}},{}).source;
}
