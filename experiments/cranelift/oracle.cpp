// SPDX-License-Identifier: GPL-2.0-only
// Real Dream-Recomp interpreter oracle, only synthetic SH-4 words.
#include "dream/runtime/devinterp/interpreter.h"
#include <array>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <vector>
int main(int argc,char** argv) {
    if(argc!=2) return 2;
    std::ofstream out(argv[1]);
    if(!out) return 2;
    using namespace dream;
    constexpr uint32_t base=0x8c010000;
    BareMemory mem;
    uint32_t seed=0x52617932;
    auto random=[&](){seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;};
    constexpr uint32_t edges[]={0,1,2,0xffffffff,0x80000000,0x7fffffff,0xffffff80,0x80};
    std::vector<std::vector<uint16_t>> blocks;
    for(uint16_t word:{0x6003,0x300c,0x3008,0x2009,0x200b,0x200a,0x6007,0x600b,0x3000,0x3002,0x3003,0x3006,0x3007,0x2008}) {
        for(auto pair:std::array<uint16_t,4>{0x0120,0x0110,0x0f00,0x00f0}) blocks.push_back({uint16_t(word|pair)});
    }
    for(uint16_t word:{0xe000,0x7000}) for(uint16_t imm:{0,1,127,128,255}) blocks.push_back({uint16_t(word|0x0500|imm)});
    for(uint16_t word:{0x4010,0x0029,0x4000,0x4001,0x4021}) for(uint16_t n:{0,7,15}) blocks.push_back({uint16_t(word|(n<<8))});
    blocks.push_back({0x0008,0x0129,0x0018,0x0229,0x0009});
    blocks.push_back({0xe180,0x7101,0x6213,0x312c,0x4110,0x0329,0x4121,0x231a});
    constexpr uint32_t data_base=0x8c020000;
    const size_t integer_blocks=blocks.size();
    for(uint16_t word:{0x6000,0x6001,0x6002,0x6004,0x6005,0x6006,
                       0x2000,0x2001,0x2002,0x2004,0x2005,0x2006}){
        for(auto pair:std::array<uint16_t,3>{0x0120,0x0110,0x0f00})blocks.push_back({uint16_t(word|pair)});
    }
    blocks.push_back({0x2122,0x6312,0x2126,0x6416});
    blocks.push_back({0x2114,0x6114});
    blocks.push_back({0x2120,0x6310,0x2121,0x6411});
    // 83 integer + 39 memory blocks, each with 128 contexts.
    size_t count=0;
    for(size_t block=0;block<blocks.size();++block) {
        const auto& words=blocks[block];
        for(size_t i=0;i<words.size();++i) mem.write16(base+uint32_t(i*2),words[i]);
        for(unsigned trial=0;trial<128;++trial) {
            sh4::Ctx c{};
            for(unsigned r=0;r<16;++r) c.r[r]=trial<64?edges[(trial+r)%8]:random();
            if(trial<64) { c.r[1]=edges[trial/8]; c.r[2]=edges[trial%8]; }
            if(block>=integer_blocks){
                const uint32_t addr=data_base+4+4*(trial%14);
                const uint16_t first=words[0];
                const unsigned n=(first>>8)&15,m=(first>>4)&15;
                if((first&0xf000)==0x6000)c.r[m]=addr;
                else c.r[n]=addr;
            }
            std::array<uint8_t,64> ram{};
            for(unsigned k=0;k<ram.size();++k){
                ram[k]=uint8_t(trial<64?edges[(trial+k)%8]:random());
                mem.write8(data_base+k,ram[k]);
            }
            c.t=trial&1; c.sr=c.t; c.pc=base; c.next_event=UINT64_MAX;
            auto before=c;
            devinterp::Options opts;
            opts.call_translated=false;
            // Straight-line code has no return instruction: stop exactly at the
            // instruction budget, then verify the resulting guest PC.
            opts.max_instructions=words.size();
            devinterp::Stats stats;
            const auto stop=devinterp::run(c,mem,base+uint32_t(words.size()*2),opts,&stats);
            if(stop!=devinterp::Stop::StepLimit || stats.instructions!=words.size() ||
               c.pc!=base+uint32_t(words.size()*2) || c.cycles!=words.size() || stats.native_calls!=0) {
                std::cerr<<"Interpreter failed at case "<<count<<" pc=0x"<<std::hex<<c.pc
                         <<" steps="<<std::dec<<stats.instructions<<" cycles="<<c.cycles<<"\n";return 1;
            }
            out<<std::dec<<words.size()<<std::hex;
            for(auto w:words)out<<' '<<w;
            for(auto v:before.r)out<<' '<<v;
            out<<' '<<before.t;
            for(auto v:c.r)out<<' '<<v;
            out<<' '<<c.t<<' '<<std::setfill('0');
            for(auto v:ram)out<<std::setw(2)<<unsigned(v);
            out<<' ';
            for(unsigned k=0;k<ram.size();++k)out<<std::setw(2)<<unsigned(mem.read8(data_base+k));
            out<<'\n';
            ++count;
        }
    }
    if(count!=122*128) { std::cerr<<"Unexpected reference count\n";return 1; }
    std::cout<<"Generated "<<count<<" interpreter reference cases\n";
    return out?0:1;
}
