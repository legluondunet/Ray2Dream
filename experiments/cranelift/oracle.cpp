// SPDX-License-Identifier: GPL-2.0-only
// Real Dream-Recomp interpreter oracle, only synthetic SH-4 words.
#include "dream/runtime/devinterp/interpreter.h"
#include "dream/translator/sh4/decoder.h"
#include "dream/runtime/fenv.h"
#include <array>
#include <bit>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <vector>
int main(int argc,char** argv) {
    if(argc!=4) return 2;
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
    const size_t flow_blocks=blocks.size();
    // Conditional branches: positive, negative and zero displacement, both T states.
    for(uint16_t word:{0x8900,0x8b00,0x8d00,0x8f00}) {
        for(uint16_t disp:{0,2,254}) {
            if(word==0x8d00||word==0x8f00)
                blocks.push_back({uint16_t(word|disp),uint16_t(disp==2?0x0018:0x0008)});
            else blocks.push_back({uint16_t(word|disp)});
        }
    }
    // BRA/BSR: signed displacement, BSR must expose new PR in its delay slot.
    for(uint16_t word:{0xa000,0xb000}) for(uint16_t disp:{0,7,0xffe})
        blocks.push_back({uint16_t(word|disp),uint16_t(word==0xb000?0x032a:0x7101)});
    // JMP/JSR/BRAF/BSRF: capture register target before the slot changes it.
    for(uint16_t word:{0x412b,0x410b,0x0223,0x0203}) {
        blocks.push_back({word,uint16_t((word&0xf000)==0x4000?0x7102:0x7202)});
        blocks.push_back({word,0x032a});
    }
    // RTS must capture old PR before slot writes it.
    blocks.push_back({0x000b,0x432a});
    blocks.push_back({0x000b,0x032a});
    // Extra straight-line prefix cases verify control decisions after ALU changes.
    blocks.push_back({0x3120,0x8902});
    blocks.push_back({0x3110,0x8902});
    blocks.push_back({0x0018,0x8d00,0x0008});
    blocks.push_back({0x0008,0x8f02,0x0018});
    blocks.push_back({0x432a,0x000b,0x7101});
    blocks.push_back({0x432a,0x042a});
    const size_t fpu_blocks=blocks.size();
    for(uint16_t word:{0xf000,0xf001,0xf002,0xf003,0xf004,0xf005,0xf00c})
        for(uint16_t pair:{0x0120,0x0110,0x0f00,0x00f0})blocks.push_back({uint16_t(word|pair)});
    for(uint16_t word:{0xf04d,0xf05d,0xf06d,0xf08d,0xf09d,0xf00d,0xf01d})
        for(uint16_t n:{0,7,15})blocks.push_back({uint16_t(word|(n<<8))});
    blocks.push_back({0xf08d,0xf19d,0xf010,0xf014,0x0229,0xf01d,0xf30d});
    blocks.push_back({0xf19d,0xf24d,0xf12c,0xf150,0xf15d,0xf06d});
    const size_t vector_blocks=blocks.size();
    for(uint16_t word:{0xf02d,0xf03d})for(uint16_t n:{0,7,15})
        blocks.push_back({uint16_t(word|(n<<8))});
    for(uint16_t n=0;n<16;++n)blocks.push_back({uint16_t(0xf0ed|(n<<8))});
    for(uint16_t n:{0,4,8,12})blocks.push_back({uint16_t(0xf1fd|(n<<8))});
    blocks.push_back({0xf02d,0xf03d,0xf10d,0xf11d});
    blocks.push_back({0xf1fd,0xf1ed,0xf32c,0xf33d});
    const size_t double_blocks=blocks.size();
    for(uint16_t word:{0xf000,0xf001,0xf002,0xf003,0xf004,0xf005})
        for(uint16_t pair:{0x0240,0x0220,0x0e00})blocks.push_back({uint16_t(word|pair)});
    for(uint16_t word:{0xf06d,0xf02d,0xf03d,0xf0ad,0xf0bd})
        for(uint16_t n:{0,6,14})blocks.push_back({uint16_t(word|(n<<8))});
    blocks.push_back({0xf02d,0xf0bd,0xf2ad,0xf024,0xf221,0xf23d});
    const size_t extra_integer_blocks=blocks.size();
    for(uint16_t word:{0x6008,0x6009,0x200d,0x600c,0x600d,0x600e,0x600f})
        for(uint16_t pair:{0x0120,0x0110,0x0f00,0x00f0})blocks.push_back({uint16_t(word|pair)});
    for(uint16_t word:{0x4011,0x4015})
        for(uint16_t n:{0,7,15})blocks.push_back({uint16_t(word|(n<<8))});
    for(uint16_t word:{0x8800,0xc800,0xc900,0xca00,0xcb00})
        for(uint16_t imm:{0,1,127,128,255})blocks.push_back({uint16_t(word|imm)});
    for(uint16_t word:{0x4020,0x4008,0x4018,0x4028,0x4009,0x4019,0x4029,0x4004,0x4005,0x4024,0x4025})
        for(uint16_t n:{0,7,15})blocks.push_back({uint16_t(word|(n<<8))});
    const size_t address_blocks=blocks.size();
    for(uint16_t word:{0x0004,0x0005,0x0006,0x000c,0x000d,0x000e})
        for(uint16_t pair:{0x0120,0x0110,0x0f00,0x00f0})blocks.push_back({uint16_t(word|pair)});
    for(uint16_t word:{0x1000,0x5000})
        for(uint16_t pair:{0x0120,0x0110,0x0f00,0x00f0})
            for(uint16_t disp:{0,7,15})blocks.push_back({uint16_t(word|pair|disp)});
    for(uint16_t word:{0x8000,0x8100,0x8400,0x8500})
        for(uint16_t reg:{0,1,15})
            for(uint16_t disp:{0,7,15})blocks.push_back({uint16_t(word|(reg<<4)|disp)});
    for(uint16_t word:{0xc000,0xc100,0xc200,0xc400,0xc500,0xc600})
        for(uint16_t disp:{0,1,127,255})blocks.push_back({uint16_t(word|disp)});
    for(uint16_t word:{0x0012,0x401e})
        for(uint16_t n:{0,7,15})blocks.push_back({uint16_t(word|(n<<8))});
    blocks.push_back({0x411e,0xc202,0xc602,0x0312});
    blocks.push_back({0x1121,0x5311});
    const size_t pcrel_blocks=blocks.size();
    for(uint16_t word:{0x9000,0xd000})
        for(uint16_t n:{0,7,15})
            for(uint16_t disp:{0,1,127,255})blocks.push_back({uint16_t(word|(n<<8)|disp)});
    for(uint16_t disp:{0,1,127,255})blocks.push_back({uint16_t(0xc700|disp)});
    const size_t byte_blocks=blocks.size();
    for(uint16_t word:{0xcc00,0xcd00,0xce00,0xcf00})
        for(uint16_t imm:{0,1,127,128,255})blocks.push_back({uint16_t(word|imm)});
    const size_t special_blocks=blocks.size();
    for(uint16_t word:{0x005a,0x405a,0x4022,0x4026,0x4013,0x4017,0x4052,0x4056})
        for(uint16_t n:{0,7,15})blocks.push_back({uint16_t(word|(n<<8))});
    blocks.push_back({0x4f22,0x4f17,0x0712});
    const size_t arithmetic_blocks=blocks.size();
    for(uint16_t word:{0x300e,0x300a,0x600a,0x300f,0x300b,0x400c,0x400d,
                       0x200c,0x0007,0x200e,0x200f,0x3005,0x300d})
        for(uint16_t pair:{0x0120,0x0110,0x0f00,0x00f0})blocks.push_back({uint16_t(word|pair)});
    blocks.push_back({0x0028});
    for(uint16_t word:{0x000a,0x400a,0x001a,0x401a,0x4002,0x4006,0x4012,0x4016})
        for(uint16_t n:{0,7,15})blocks.push_back({uint16_t(word|(n<<8))});
    blocks.push_back({0x312d,0x030a,0x041a,0x0028});
    blocks.push_back({0x4f02,0x4f16,0x031a});
    const size_t division_blocks=blocks.size();
    for(uint16_t word:{0x2007,0x3004,0x000f,0x400f})
        for(uint16_t pair:{0x0120,0x0110,0x0f00,0x00f0})blocks.push_back({uint16_t(word|pair)});
    blocks.push_back({0x0019});blocks.push_back({0x0048});blocks.push_back({0x0058});
    for(uint16_t n:{0,7,15})blocks.push_back({uint16_t(0x0002|(n<<8))});
    blocks.push_back({0x0019,0x3124,0x4124,0x3124,0x0302});
    blocks.push_back({0x2127,0x3124,0x3124,0x0302});
    blocks.push_back({0x0058,0x012f,0x030a,0x041a,0x0048});
    const size_t mode_blocks=blocks.size();
    blocks.push_back({0xf3fd});blocks.push_back({0xfbfd});
    for(uint16_t word:{0x006a,0x406a,0x4062,0x4066})
        for(uint16_t n:{0,7,15})blocks.push_back({uint16_t(word|(n<<8))});
    // Exercise all front/back pair directions and pair aliases.
    for(uint16_t pair:{0x0240,0x0250,0x0340,0x0350,0x0220,0x0330,0x0f00,0x00f0})
        blocks.push_back({uint16_t(0xf00c|pair)});
    blocks.push_back({0xfbfd,0xf3fd,0xf23c,0xf3fd,0xfbfd});
    blocks.push_back({0x416a,0xf24c,0x026a});
    const size_t fp_memory_blocks=blocks.size();
    for(uint16_t word:{0xf006,0xf007,0xf008,0xf009,0xf00a,0xf00b})
        for(uint16_t pair:{0x0120,0x0210,0x0320,0x0230,0x0f00,0x00f0,0x0000})
            blocks.push_back({uint16_t(word|pair)});
    blocks.push_back({0xf3fd,0xf129,0xf21b,0xf3fd});
    blocks.push_back({0xf12a,0xf318,0xfbfd,0xf318});
    const size_t system_blocks=blocks.size();
    for(uint16_t word:{0x0022,0x402e,0x4023,0x4027,0x0032,0x403e,0x4033,0x4037,
                       0x0042,0x404e,0x4043,0x4047,0x00fa,0x40fa,0x40f2,0x40f6,0x003a,0x4032})
        for(uint16_t n:{0,7,15})blocks.push_back({uint16_t(word|(n<<8))});
    for(uint16_t word:{0x0082,0x408e,0x4083,0x4087})
        for(uint16_t fields:{0x0000,0x0770,0x0f30,0x0120})blocks.push_back({uint16_t(word|fields)});
    blocks.push_back({0x4f23,0x4f37,0x0332});
    blocks.push_back({0x41ae,0x02a2,0x4fa3,0x4fb7,0x03b2});
    const size_t rsqrt_blocks=blocks.size();
    for(uint16_t n:{0,7,15})blocks.push_back({uint16_t(0xf07d|(n<<8))});
    const size_t sr_blocks=blocks.size();
    for(uint16_t word:{0x400e,0x4007,0x4003,0x401b})
        for(uint16_t n:{0,1,7,8,15})blocks.push_back({uint16_t(word|(n<<8))});
    blocks.push_back({0x410e,0x0202,0x410e,0x0302});
    blocks.push_back({0x4f03,0x4f07,0x0202});
    blocks.push_back({0x411b,0x0229,0x411b,0x0329});
    const size_t cache_blocks=blocks.size();
    for(uint16_t word:{0x0083,0x0093,0x00a3,0x00b3,0x00c3})
        for(uint16_t n:{0,1,7,15})blocks.push_back({uint16_t(word|(n<<8))});
    blocks.push_back({0x01c3,0x0183,0x0193,0x01a3,0x01b3,0x6212});
    const size_t fmac_blocks=blocks.size();
    for(uint16_t pair:{0x0000,0x0010,0x0100,0x0110,0x0120,0x0210,0x0f00,0x00f0,0x0ff0,0x0f10,0x0170,0x0710})
        blocks.push_back({uint16_t(0xf00e|pair)});
    blocks.push_back({0xf12e,0xf21e,0xf00e});
    const size_t fenv_blocks=blocks.size();
    for(uint16_t word:{0xf000,0xf001,0xf002,0xf003})
        for(uint16_t pair:{0x0120,0x0210})blocks.push_back({uint16_t(word|pair)});
    for(uint16_t word:{0xf06d,0xf02d,0xf03d})
        for(uint16_t n:{1,2})blocks.push_back({uint16_t(word|(n<<8))});
    blocks.push_back({0x416a,0xf123,0x426a,0xf123});
    blocks.push_back({0x4166,0xf123,0x0009});
    blocks.push_back({0x416a,0xf120,0xf123});
    const size_t fenv_double=blocks.size();
    for(uint16_t word:{0xf000,0xf001,0xf002,0xf003})blocks.push_back({uint16_t(word|0x0240)});
    blocks.push_back({0xf26d});
    // 854 existing + 22 rounding/denormal blocks.
    constexpr float finite[]={-128.0f,-3.25f,-1.0f,-0.5f,0.5f,1.0f,3.25f,128.0f};
    constexpr uint32_t special[]={0,0x80000000u,0x3f800000u,0xbf800000u,0x7f800000u,0xff800000u,0x7fc12345u,0xffc54321u};
    auto put_fp=[](std::ostream& dst,const sh4::Ctx& c){
        for(float v:c.fr)dst<<' '<<std::bit_cast<uint32_t>(v);
        dst<<' '<<c.fpul<<' '<<c.fpscr;
        for(float v:c.xf)dst<<' '<<std::bit_cast<uint32_t>(v);
        dst<<' '<<c.gbr<<' '<<c.mach<<' '<<c.macl<<' '<<(c.sr&~sh4::SR_T);
        dst<<' '<<c.vbr<<' '<<c.ssr<<' '<<c.spc<<' '<<c.dbr<<' '<<c.sgr;
        for(auto v:c.r_bank)dst<<' '<<v;
        dst<<' '<<unsigned(c.next_event==0);
    };
    size_t count=0;
    for(size_t block=0;block<blocks.size();++block) {
        const auto& words=blocks[block];
        for(size_t i=0;i<words.size();++i) mem.write16(base+uint32_t(i*2),words[i]);
        for(unsigned trial=0;trial<128;++trial) {
            sh4::Ctx c{};
            for(unsigned r=0;r<16;++r) c.r[r]=trial<64?edges[(trial+r)%8]:random();
            if(trial<64) { c.r[1]=edges[trial/8]; c.r[2]=edges[trial%8]; }
            if(block>=integer_blocks && block<flow_blocks){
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
            if(block>=flow_blocks && block<fpu_blocks){
                c.r[1]=base+0x40+2*(trial%32);
                c.r[2]=trial&1?uint32_t(-16):uint32_t(16);
                c.r[3]=base+0x100+2*(trial%32);
            }
            c.t=trial&1; c.sr=c.t; c.pc=base; c.next_event=UINT64_MAX;
            c.pr=base+0x80+2*(trial%32);
            c.cycles=(trial&1)?uint64_t(0xffffffff)-trial%4:0;
            if(block>=fpu_blocks && block<extra_integer_blocks){
                const uint16_t first=words[0],kind=first&0xf00f;
                const unsigned n=(first>>8)&15,m=(first>>4)&15;
                for(unsigned j=0;j<16;++j)c.fr[j]=finite[(trial+j)%8];
                c.fpul=random();
                if(words.size()==1){
                    if(kind==0xf004||kind==0xf005||kind==0xf00c||
                       (first&0xf0ff)==0xf04d||(first&0xf0ff)==0xf05d||
                       (first&0xf0ff)==0xf01d){
                        c.fr[n]=std::bit_cast<float>(special[trial%8]);
                        if(n!=m)c.fr[m]=std::bit_cast<float>(special[(trial/8)%8]);
                    }else if((first&0xf0ff)==0xf06d){
                        c.fr[n]=trial%8==0?0.0f:float(1+trial%127);
                    }else if(kind<=0xf003 && kind>=0xf000){
                        c.fr[n]=finite[trial%8];if(n!=m)c.fr[m]=finite[(trial/8)%8];
                    }
                }else{for(unsigned j=0;j<16;++j)c.fr[j]=float(j+1);}
            }
            if(block>=vector_blocks && block<extra_integer_blocks){
                constexpr uint32_t int_edges[]={0,1,0xffffffff,0x7fffffffu,0x80000000u,0x01000001u,0xfeffffffu,0x01000003u};
                constexpr uint32_t trunc_edges[]={0,0x80000000u,0x3fc00000u,0xbfc00000u,0x4effffffu,0x4f000000u,0xcf000000u,0xcf000001u,0x7f800000u,0xff800000u,0x7fc12345u,0xffc54321u,0x3f7fffffu,0xbf7fffffu,0x00000001u,0x80000001u};
                for(unsigned j=0;j<16;++j){
                    c.fr[j]=float(int32_t(random()%8193)-4096)*0.125f;
                    c.xf[j]=float(int32_t(random()%8193)-4096)*0.125f;
                }
                c.fpul=trial<64?int_edges[trial%8]:random();
                if(words.size()==1&&(words[0]&0xf0ff)==0xf03d){
                    const unsigned n=(words[0]>>8)&15;
                    c.fr[n]=trial<64?std::bit_cast<float>(trunc_edges[trial%16]):float(int32_t(random()%1000000)-500000)*0.125f;
                }
            }
            if(block>=double_blocks && block<extra_integer_blocks){
                constexpr double normal[]={-128.0,-3.25,-1.0,-0.5,0.5,1.0,3.25,128.0};
                constexpr uint64_t special64[]={0,0x8000000000000000ull,0x3ff0000000000000ull,0xbff0000000000000ull,0x7ff0000000000000ull,0xfff0000000000000ull,0x7ff8123456789abcull,0xfff8abcdef012345ull};
                constexpr double trunc64[]={-2147483649.0,-2147483648.0,-2147483647.75,-1.75,0.0,1.75,2147483647.75,2147483648.0};
                auto set_bits=[&](unsigned n,uint64_t bits){
                    c.fr[n]=std::bit_cast<float>(uint32_t(bits>>32));
                    c.fr[n+1]=std::bit_cast<float>(uint32_t(bits));
                };
                auto set=[&](unsigned n,double v){set_bits(n,std::bit_cast<uint64_t>(v));};
                c.fpscr=sh4::FPSCR_PR;
                for(unsigned n=0;n<16;n+=2)set(n,normal[(trial+n/2)%8]);
                const uint16_t w=words[0],kind=w&0xf00f;
                const unsigned n=(w>>8)&15,m=(w>>4)&15;
                if(words.size()==1){
                    if(kind>=0xf000&&kind<=0xf003){
                        set(n,normal[trial%8]);if(n!=m)set(m,normal[(trial/8)%8]);
                    }else if(kind==0xf004||kind==0xf005){
                        set_bits(n,special64[trial%8]);if(n!=m)set_bits(m,special64[(trial/8)%8]);
                    }else if((w&0xf0ff)==0xf06d){
                        set(n,trial%8==0?0.0:double(1+trial%127));
                    }else if((w&0xf0ff)==0xf03d){
                        if(trial<64)set(n,trunc64[trial%8]);else set_bits(n,special64[trial%8]);
                    }else if((w&0xf0ff)==0xf0ad){
                        constexpr uint32_t single[]={0,0x80000000u,0x3f800000u,0xbf800000u,0x7f800000u,0xff800000u,0x3f800001u,0x00800000u};
                        c.fpul=single[trial%8];
                    }else if((w&0xf0ff)==0xf0bd){
                        constexpr double to_single[]={0.0,-0.0,1.0,-1.0,1.000000059604644775390625,1.000000178813934326171875,1e40,-1e40};
                        set(n,to_single[trial%8]);
                    }
                }
            }
            if(block>=address_blocks && block<pcrel_blocks){
                const uint16_t w=words[0],top=w&0xf000,high=w&0xff00,low=w&0xf00f;
                const unsigned n=(w>>8)&15,m=(w>>4)&15;
                // Vary the accessed address, including the last aligned word.
                const uint32_t target=data_base+4*(trial%16);
                c.gbr=random();
                if(words.size()>1){
                    c.r[1]=data_base+4*(trial%14);
                }else if(top==0&&((low>=0x0004&&low<=0x0006)||(low>=0x000c&&low<=0x000e))){
                    const bool load=low>=0x000c;
                    const unsigned reg=load?m:n;
                    if(reg==0)c.r[0]=target/2;
                    else{
                        c.r[0]=trial&1?uint32_t(-32):uint32_t(28);
                        c.r[reg]=target-c.r[0];
                    }
                }else if(top==0x1000||top==0x5000){
                    c.r[top==0x5000?m:n]=target-4*(w&15);
                }else if(high==0x8000||high==0x8100||high==0x8400||high==0x8500){
                    const unsigned width=(high==0x8100||high==0x8500)?2:1;
                    c.r[m]=target-width*(w&15);
                }else if(high==0xc000||high==0xc100||high==0xc200||
                         high==0xc400||high==0xc500||high==0xc600){
                    const unsigned width=1u<<((w>>8)&3);
                    c.gbr=target-width*(w&255);
                }
            }
            if(block>=pcrel_blocks && block<byte_blocks){
                const uint16_t w=words[0],top=w&0xf000;
                const uint32_t disp=w&255;
                if(top==0x9000||top==0xd000){
                    const uint32_t width=top==0x9000?2:4;
                    // Place the instruction before test RAM, and its literal at RAM start.
                    // Long loads also exercise PC with bit 1 set.
                    c.pc=data_base-4-disp*width;
                    if(width==4&&(trial&1))c.pc+=2;
                    mem.write16(c.pc,w);
                }else{
                    c.pc=base+2*(trial%32);
                    mem.write16(c.pc,w);
                }
            }else if(block>=byte_blocks && block<special_blocks){
                c.r[0]=trial&1?uint32_t(-32):uint32_t(28);
                c.gbr=data_base+(trial%64)-c.r[0];
            }else if(block>=special_blocks && block<arithmetic_blocks){
                c.gbr=random();c.fpul=random();
                const uint16_t w=words[0],kind=w&0xf0ff;
                const unsigned n=(w>>8)&15;
                if(words.size()>1||kind==0x4022||kind==0x4013||kind==0x4052)
                    c.r[n]=data_base+4+4*(trial%16);
                else if(kind==0x4026||kind==0x4017||kind==0x4056)
                    c.r[n]=data_base+4*(trial%16);
            }
            if(block>=arithmetic_blocks && block<division_blocks){
                c.mach=random();c.macl=random();
                const uint16_t w=words[0],kind=w&0xf0ff,low=w&0xf00f;
                const unsigned n=(w>>8)&15,m=(w>>4)&15;
                if(kind==0x4002||kind==0x4012)
                    c.r[n]=data_base+4+4*(trial%16);
                else if(kind==0x4006||kind==0x4016)
                    c.r[n]=data_base+4*(trial%16);
                else if(low==0x400c||low==0x400d){
                    constexpr uint32_t shifts[]={0,1,2,31,32,33,63,64,0xffffffffu,0xfffffffeu,0xffffffe1u,0xffffffe0u,0xffffffdfu,0x80000000u,0x80000001u,0x7fffffffu};
                    if(n!=m)c.r[n]=edges[(trial/16)%8];
                    c.r[m]=shifts[trial%16];
                }else if(words.size()==1&&w!=0x0028&&
                    kind!=0x000a&&kind!=0x001a&&kind!=0x400a&&kind!=0x401a&&trial<64){
                    c.r[n]=edges[trial/8];c.r[m]=edges[trial%8];
                    c.t=(trial/4)&1;c.sr=c.t;
                }
            }
            if(block>=division_blocks && block<mode_blocks){
                c.sr=(trial&1)|((trial&2)?sh4::SR_S:0)|((trial&4)?sh4::SR_Q:0)|((trial&8)?sh4::SR_M:0)|0x40000000u;
                c.t=trial&1;
                c.mach=random()&0x3fffffffu;c.macl=random();
                const uint16_t w=words[0],low=w&0xf00f;
                const unsigned n=(w>>8)&15,m=(w>>4)&15;
                if(low==0x000f||low==0x400f||words.size()==5&&words[0]==0x0058){
                    unsigned dn=n,dm=m;
                    if(words.size()>1){dn=1;dm=2;}
                    c.r[dn]=data_base+8*(trial%7);
                    if(dn!=dm)c.r[dm]=data_base+56-8*(trial%7);
                    // Saturation paths include signed limits. Non-saturation starts far from int64 overflow.
                    if(c.sr&sh4::SR_S){
                        c.mach=trial&16?0x00007fffu:0xffff8000u;
                        c.macl=trial&16?0xffffffffu:0;
                        if(low==0x400f)c.macl=trial&16?0x7fffffffu:0x80000000u;
                    }
                    if(trial<64){
                        uint32_t va=trial&16?0x7fff7fffu:0x80008000u;
                        uint32_t vb=0x7fff7fffu;
                        const unsigned width=low==0x400f?2:4;
                        auto write=[&](uint32_t addr,uint32_t val){
                            if(width==2)mem.write16(addr,uint16_t(val));else mem.write32(addr,val);
                        };
                        write(c.r[dn],va);write(dn==dm?c.r[dn]+width:c.r[dm],vb);
                        for(unsigned k=0;k<ram.size();++k)ram[k]=mem.read8(data_base+k);
                    }
                }else if(low==0x2007||low==0x3004){
                    if(trial<64){c.r[n]=edges[trial/8];c.r[m]=edges[trial%8];}
                }
            }
            if(block>=mode_blocks && block<fp_memory_blocks){
                constexpr uint32_t modes[]={0,sh4::FPSCR_PR,sh4::FPSCR_SZ,sh4::FPSCR_FR,
                    sh4::FPSCR_PR|sh4::FPSCR_SZ,sh4::FPSCR_PR|sh4::FPSCR_FR,
                    sh4::FPSCR_SZ|sh4::FPSCR_FR,sh4::FPSCR_PR|sh4::FPSCR_SZ|sh4::FPSCR_FR};
                c.fpscr=modes[trial%8];
                for(unsigned j=0;j<16;++j){
                    c.fr[j]=std::bit_cast<float>(random());
                    c.xf[j]=std::bit_cast<float>(random());
                }
                const uint16_t w=words[0],kind=w&0xf0ff;
                const unsigned n=(w>>8)&15;
                if(kind==0x406a)c.r[n]=modes[(trial/8)%8]|(trial&64?0xffc00000u:0);
                if(kind==0x4062)c.r[n]=data_base+4+4*(trial%16);
                if(kind==0x4066){
                    c.r[n]=data_base+4*(trial%16);
                    mem.write32(c.r[n],modes[(trial/8)%8]|(trial&64?0xffc00000u:0));
                    for(unsigned k=0;k<ram.size();++k)ram[k]=mem.read8(data_base+k);
                }
            }
            if(block>=fp_memory_blocks && block<system_blocks){
                constexpr uint32_t modes[]={0,sh4::FPSCR_PR,sh4::FPSCR_SZ,sh4::FPSCR_FR,
                    sh4::FPSCR_PR|sh4::FPSCR_SZ,sh4::FPSCR_PR|sh4::FPSCR_FR,
                    sh4::FPSCR_SZ|sh4::FPSCR_FR,sh4::FPSCR_PR|sh4::FPSCR_SZ|sh4::FPSCR_FR};
                c.fpscr=modes[trial%8];
                for(unsigned j=0;j<16;++j){
                    c.fr[j]=std::bit_cast<float>(random());
                    c.xf[j]=std::bit_cast<float>(random());
                }
                const uint32_t width=(c.fpscr&sh4::FPSCR_SZ)?8:4;
                const uint32_t target=data_base+8*((trial/8)%8);
                const uint16_t w=words[0],kind=w&15;
                const unsigned n=(w>>8)&15,m=(w>>4)&15;
                if(words.size()>1){
                    c.r[2]=data_base+16;
                    c.r[1]=data_base+32;
                }else{
                    const bool load=kind==6||kind==8||kind==9;
                    const unsigned gpr=load?m:n;
                    if(kind==6||kind==7){
                        if(gpr==0)c.r[0]=target/2;
                        else{
                            c.r[0]=trial&8?uint32_t(-32):uint32_t(28);
                            c.r[gpr]=target-c.r[0];
                        }
                    }else c.r[gpr]=target+(kind==11?width:0);
                }
            }
            if(block>=system_blocks && block<rsqrt_blocks){
                c.sr=0x40000000u|(trial&1);
                c.vbr=random();c.ssr=random();c.spc=random();c.dbr=random();c.sgr=random();
                for(auto& v:c.r_bank)v=random();
                const uint16_t w=words[0],kind=w&0xf0ff,bank=w&0xf08f;
                const unsigned n=(w>>8)&15;
                if(words.size()>1)c.r[15]=data_base+4+4*(trial%16);
                else if(kind==0x4023||kind==0x4033||kind==0x4043||kind==0x40f2||kind==0x4032||bank==0x4083)
                    c.r[n]=data_base+4+4*(trial%16);
                else if(kind==0x4027||kind==0x4037||kind==0x4047||kind==0x40f6||bank==0x4087)
                    c.r[n]=data_base+4*(trial%16);
            }else if(block>=rsqrt_blocks && block<sr_blocks){
                // FSRRA is defined here against the reference's float sqrt and reciprocal.
                c.fpscr=(trial&1?sh4::FPSCR_SZ:0)|(trial&2?sh4::FPSCR_FR:0);
                const unsigned n=(words[0]>>8)&15;
                constexpr uint32_t values[]={0,0x80000000u,0x3f800000u,0x40000000u,
                    0x40800000u,0x7f800000u,0x00800000u,0x7f7fffffu};
                c.fr[n]=trial<64?std::bit_cast<float>(values[trial%8]):float(1+random()%1000000)*0.125f;
            }
            if(block>=sr_blocks && block<cache_blocks){
                constexpr uint32_t modes[]={0x40000000u,0x60000000u,0x500000f0u,0x700000f0u,
                    0x40000303u,0x60008001u,0xffffffffu,0};
                c.sr=(modes[trial%8]&0x700083f2u)|c.t;
                for(auto& v:c.r_bank)v=random();
                const uint16_t w=words[0],kind=w&0xf0ff;
                const unsigned n=(w>>8)&15;
                if(kind==0x400e){
                    c.r[n]=modes[(trial/8)%8];
                    if(words.size()>1)c.r_bank[n]=modes[(trial/16)%8];
                }else if(kind==0x4007){
                    c.r[n]=data_base+4*(trial%16);
                    mem.write32(c.r[n],modes[(trial/8)%8]);
                    for(unsigned k=0;k<ram.size();++k)ram[k]=mem.read8(data_base+k);
                }else if(kind==0x4003)c.r[n]=data_base+4+4*(trial%16);
                else if(kind==0x401b){
                    c.r[n]=data_base+(trial%64);
                    mem.write8(c.r[n],uint8_t(trial<64?trial%4:random()));
                    for(unsigned k=0;k<ram.size();++k)ram[k]=mem.read8(data_base+k);
                }
            }
            if(block>=cache_blocks && block<fmac_blocks){
                const uint16_t w=words[0],kind=w&0xf0ff;
                const unsigned n=(w>>8)&15;
                if(kind==0x00c3)c.r[n]=data_base+4*(trial%16);
                else if(kind==0x0083){
                    // Ordinary addresses, including neighbors of the store queue range.
                    constexpr uint32_t addresses[]={0,0x8c020000u,0xdfffffffu,0xe4000000u,0xffffffffu};
                    c.r[n]=trial<64?addresses[trial%5]:random();
                    if((c.r[n]&0xfc000000u)==0xe0000000u)c.r[n]^=0x04000000u;
                }
            }
            if(block>=fmac_blocks && block<fenv_blocks){
                c.fpscr=(trial&1?sh4::FPSCR_SZ:0)|(trial&2?sh4::FPSCR_FR:0);
                for(unsigned j=0;j<16;++j){
                    c.fr[j]=trial<64?finite[(trial+j)%8]:std::bit_cast<float>(0x3f000000u|(random()&0x807fffffu));
                }
                if(trial>=112&&words.size()==1){
                    const unsigned n=(words[0]>>8)&15,m=(words[0]>>4)&15;
                    if(n!=m&&n!=0&&m!=0){
                        c.fr[0]=std::bit_cast<float>(0x3f800001u);
                        c.fr[m]=std::bit_cast<float>(0x3f7fffffu);
                        c.fr[n]=-1.0f;
                    }
                }
            }
            if(block>=fenv_blocks){
                c.fpscr=(trial&3)|((trial&4)?sh4::FPSCR_DN:0);
                constexpr uint32_t bits[]={0x3f800001u,0x3f7fffffu,0x00800000u,1,0x80000001u,0x007fffffu,0x3eaaaaabu,0xbf800001u};
                for(unsigned j=0;j<16;++j)c.fr[j]=std::bit_cast<float>(bits[(trial/8+j)%8]);
                c.fpul=trial&8?0x01000001u:0xfeffffffu;
                const uint16_t w=words[0],low=w&0xf00f,kind=w&0xf0ff;
                const unsigned n=(w>>8)&15,m=(w>>4)&15;
                if(block>=fenv_double){
                    c.fpscr|=sh4::FPSCR_PR;
                    constexpr uint64_t db[]={0x3ff0000000000001ull,0x3fefffffffffffffull,0x0010000000000000ull,1ull,0x000fffffffffffffull,0x3fd5555555555555ull};
                    auto put=[&](unsigned idx,uint64_t v){c.fr[idx]=std::bit_cast<float>(uint32_t(v>>32));c.fr[idx+1]=std::bit_cast<float>(uint32_t(v));};
                    put(2,db[(trial/8)%6]);put(4,0x4008000000000000ull);
                }else if(words.size()>1){
                    c.r[1]=((trial+1)&3)|((trial&8)?sh4::FPSCR_DN:0);
                    c.r[2]=((trial+2)&3)|((trial&16)?sh4::FPSCR_DN:0);
                    c.fr[1]=std::bit_cast<float>(bits[(trial/8)%8]);c.fr[2]=3.0f;
                    if(kind==0x4066){
                        uint32_t mode=c.r[1];c.r[1]=data_base+4*(trial%16);mem.write32(c.r[1],mode);
                        for(unsigned k=0;k<ram.size();++k)ram[k]=mem.read8(data_base+k);
                    }
                }else if(low==0xf003)c.fr[m]=3.0f;
                else if(kind==0xf06d)c.fr[n]=std::bit_cast<float>(bits[(trial/8)%8]&0x7fffffffu);
            }
            dream::fenv::apply(dream::fenv::from_fpscr(c.fpscr));
            auto before=c;
            devinterp::Options opts;
            opts.call_translated=false;
            // Stop at the basic-block instruction budget; never execute the branch target.
            opts.max_instructions=words.size();
            devinterp::Stats stats;
            const auto stop=devinterp::run(c,mem,0x8c030000,opts,&stats);
            dream::fenv::reset_host();
            if(stop!=devinterp::Stop::StepLimit || stats.instructions!=words.size() ||
               ((block<flow_blocks||block>=fpu_blocks) && c.pc!=before.pc+uint32_t(words.size()*2)) ||
               c.cycles<before.cycles+words.size() || c.cycles>before.cycles+words.size()+1 || stats.native_calls!=0) {
                std::cerr<<"Interpreter failed at case "<<count<<" pc=0x"<<std::hex<<c.pc
                         <<" steps="<<std::dec<<stats.instructions<<" cycles="<<c.cycles<<"\n";return 1;
            }
            out<<std::dec<<words.size()<<std::hex;
            for(auto w:words)out<<' '<<w;
            for(auto v:before.r)out<<' '<<v;
            out<<' '<<before.t<<' '<<before.pc<<' '<<before.pr;put_fp(out,before);
            for(auto v:c.r)out<<' '<<v;
            out<<' '<<c.t<<' '<<c.pc<<' '<<c.pr;put_fp(out,c);
            out<<' '<<before.cycles<<' '<<c.cycles<<' '<<std::setfill('0');
            for(auto v:ram)out<<std::setw(2)<<unsigned(v);
            out<<' ';
            for(unsigned k=0;k<ram.size();++k)out<<std::setw(2)<<unsigned(mem.read8(data_base+k));
            out<<'\n';
            ++count;
        }
    }
    if(count!=876*128) { std::cerr<<"Unexpected reference count\n";return 1; }
    std::cout<<"Generated "<<count<<" interpreter reference cases\n";
    if(!out)return 1;
    std::ofstream programs(argv[2]);
    if(!programs)return 2;
    // Four complete synthetic programs. The final one is evaluated after a guarded patch.
    // 0: counted loop; 1: call / return; 2: memory + indirect jump; 3: patched immediate.
    const std::vector<std::vector<uint16_t>> images={
        {0xe000,0x7011,0x4110,0x8bfc,0x0009},
        {0xe005,0xb003,0x7001,0xa004,0x0009,0x0009,0x7002,0x000b,0x7004},
        {0x2102,0x6212,0x432b,0x7201,0xa000,0x0009,0x7202},
        {0xe003,0x7010,0x0009}
    };
    // Note: normal completion is by instruction budget-independent forward transfer or
    // reaching the end via a final BRA with NOP. The interpreter stops on branch to sentinel.
    size_t program_count=0;
    for(size_t image=0;image<images.size();++image){
        auto original=images[image];
        // Add an explicit terminal jump to the end sentinel to make the interpreter stop.
        original.push_back(0xa000);original.push_back(0x0009);
        auto evaluated=original;
        if(image==3){
            if(evaluated[0]!=0xe003)return 1;
            evaluated[0]=0xe007;
        }
        const uint32_t end=base+uint32_t(original.size()*2);
        for(size_t i=0;i<evaluated.size();++i)mem.write16(base+uint32_t(i*2),evaluated[i]);
        for(unsigned trial=0;trial<128;++trial){
            sh4::Ctx ctx{};
            for(auto& v:ctx.r)v=random();
            ctx.r[1]=image==0?1+trial%32:data_base+4*(trial%16);
            ctx.r[3]=base+12;
            ctx.pc=base;ctx.pr=base+0x100;ctx.t=trial&1;ctx.sr=ctx.t;
            ctx.next_event=UINT64_MAX;ctx.cycles=0xfffffff0ull+trial;
            std::array<uint8_t,64> ram{};
            for(unsigned k=0;k<ram.size();++k){ram[k]=uint8_t(random());mem.write8(data_base+k,ram[k]);}
            const auto before=ctx;
            devinterp::Options opts;opts.call_translated=false;opts.max_instructions=4096;
            devinterp::Stats stats;
            const auto stop=devinterp::run(ctx,mem,end,opts,&stats);
            if(stop!=devinterp::Stop::Returned||stats.native_calls!=0){
                std::cerr<<"Program oracle failed "<<image<<" trial "<<trial<<"\n";return 1;
            }
            // Returned from BRA-to-sentinel leaves interpreter PC on the branch itself.
            // Normalize to the actual architectural next PC, as in the dispatcher.
            ctx.pc=end;
            programs<<std::dec<<original.size()<<std::hex;
            for(auto w:original)programs<<' '<<w;
            for(auto v:before.r)programs<<' '<<v;
            programs<<' '<<before.t<<' '<<before.pc<<' '<<before.pr;put_fp(programs,before);
            for(auto v:ctx.r)programs<<' '<<v;
            programs<<' '<<ctx.t<<' '<<ctx.pc<<' '<<ctx.pr;put_fp(programs,ctx);
            programs<<' '<<before.cycles<<' '<<ctx.cycles<<' '<<std::setfill('0');
            for(auto v:ram)programs<<std::setw(2)<<unsigned(v);
            programs<<' ';
            for(unsigned k=0;k<ram.size();++k)programs<<std::setw(2)<<unsigned(mem.read8(data_base+k));
            programs<<'\n';++program_count;
        }
    }
    std::cout<<"Generated "<<program_count<<" complete program reference cases\n";
    if(!programs||program_count!=512)return 1;
    std::ofstream coverage(argv[3]);
    if(!coverage)return 2;
    for(uint32_t w=0;w<65536;++w){
        const auto ins=sh4::decode(uint16_t(w));
        coverage<<std::hex<<w<<std::dec<<' '<<unsigned(ins.op)<<' '<<unsigned(ins.sh4a_only)<<'\n';
    }
    return coverage?0:1;
}
