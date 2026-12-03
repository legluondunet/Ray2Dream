#include "dream/runtime/mem/dc_memory.h"
#include <cassert>
#include <cstdio>
#include <vector>
using dream::mem::DcMemory;
struct Reg final : dream::mem::MmioHandler {
    unsigned value=0;
    unsigned read(std::uint32_t,unsigned) override { return value; }
    void write(std::uint32_t,std::uint32_t v,unsigned) override { value=v; }
};
int main(){
    DcMemory m;
    unsigned checks=0;
    auto check=[&](bool v){++checks;if(!v){std::fprintf(stderr,"check %u failed\n",checks);std::abort();}};
    std::vector<std::uint32_t> events;
    check(!m.tracing_writes());
    m.ram_probe_root=0x1000; m.ram_probe_root_size=4;
    m.on_ram_probe=[&](std::uint32_t a,unsigned){
        events.push_back(a);
        if ((a&0xffffff)==0x1000){
            auto root=m.read32(0x8c001000);
            m.ram_probe_table=(root&0xffffff)+28;
            m.ram_probe_table_size=64;
        }
    };
    check(m.tracing_writes());
    m.write32(0xac001000,0x8c002000);
    check(events.size()==1 && m.ram_probe_table==0x201c);
    m.write32(0x0d002020,0x53414745);
    check(events.size()==2 && m.read32(0x8c002020)==0x53414745);
    m.write8(0x8c00201b,0x12);check(events.size()==2);
    m.write16(0x8c00201b,0x1234);check(events.size()==3);
    m.write32(0x8c00205c,0x12345678);check(events.size()==3);
    m.write64(0x8c002018,0xaabbccddeeff0011ull);check(events.size()==4);
    m.write32(0x8c001000,0x8c003000);check(events.size()==5 && m.ram_probe_table==0x301c);
    m.write32(0x8c002020,0);check(events.size()==5);
    m.write32(0x8c003020,0xdeadbeef);check(events.size()==6);
    m.set_qacr(1,3<<2);for(unsigned i=0;i<8;i++)m.sq_write32(0xe0000020+i*4,i);
    m.sq_flush(0xe0003020);check(events.size()==14);
    m.write32(0xa4001000,123);check(events.size()==14);
    m.on_ram_probe={};check(!m.tracing_writes());
    m.write32(0x8c003020,0);check(events.size()==14);
    Reg r; m.map_mmio(0x005f6900,0x005f6a00,&r);unsigned calls=0;
    m.on_watch_write=[&](std::uint32_t a,std::uint32_t v,unsigned n){check(a==0xa05f6930 && n==4);check(r.value!=v);++calls;};
    m.write32(0xa05f6930,0x00280fec);check(r.value==0x00280fec);
    m.write32(0xa05f6930,0);check(r.value==0);
    m.write32(0xa05f6920,0x123);check(calls==2);
    std::printf("Pointer watch regression: %u assertions passed\n",checks);
}
