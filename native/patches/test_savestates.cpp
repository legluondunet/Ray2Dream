#include <algorithm>
#include "dream/runtime/system.h"
#include "dream/runtime/hle/bios.h"
#include "dream/runtime/pvr/core.h"
#include "dream/runtime/sh4/dmac.h"
#include "dream/runtime/holly/sysblock.h"
#include "dream/runtime/holly/g2dma.h"
#include "dream/runtime/maple/maple.h"
#include "dream/runtime/aica/aica.h"
#include "dream/runtime/aica/rtc.h"
#include "state_codec.hpp"
#include <cassert>
#include <iostream>
using namespace dream;
struct Fixture {
 System sys;
 hle::Bios bios{sys};
 pvr::Core pvr{sys.sched,sys.holly,sys.spg,sys.memory};
 sh4::Dmac dma{sys.memory};holly::SysBlock sb{dma,sys.holly,sys.memory,pvr};
 holly::G2Dma g2{sys.sched,sys.holly,sys.memory};maple::Bus bus{sys.sched,sys.holly,sys.memory};
 maple::Controller* pad=nullptr;maple::MemoryCard* card=nullptr;
 aica::Aica a{sys.sched,sys.holly,sys.memory};aica::Rtc rtc{123456};
 mem::RegisterFile r0{0,64},r1{0,64},r2{0,8},r3{0,20},r4{0,9},r5{0,4},r6{0,16};
 std::vector<std::int16_t> pcm;
 Fixture() {auto pp=std::make_unique<maple::Controller>();pad=pp.get();bus.attach(0,std::move(pp));auto cc=std::make_unique<maple::MemoryCard>();card=cc.get();card->format();bus.attach_expansion(0,0,std::move(cc));a.on_sample=[this](auto l,auto r){pcm.push_back(l);pcm.push_back(r);};}
 StateCodec codec(){return {sys,bios,pvr,dma,sb,g2,bus,*pad,card,a,rtc,{&r0,&r1,&r2,&r3,&r4,&r5,&r6},12345};}
 void advance(std::uint64_t n){sys.ctx.cycles+=n;sys.sched.advance_to(sys.ctx.cycles);}
 void setup(){
  sys.ctx.pc=0x0c010000;sys.ctx.r[5]=0x12345678;sys.ctx.fr[0]=1.25f;
  sys.memory.write32(0x0c001000,0xdeadbeef);sys.memory.vram()[33]=0x42;sys.memory.flash()[100]=0x15;sys.memory.set_qacr(0,0x10);
  sys.tmu.write(sh4::Tmu::kBase+8,20,4);sys.tmu.write(sh4::Tmu::kBase+12,20,4);sys.tmu.write(sh4::Tmu::kBase+16,0x20,2);sys.tmu.write(sh4::Tmu::kBase+4,1,1);
  auto w=[&](unsigned o,unsigned v){a.write(aica::Aica::kRegBase+o,v,2);};
  // ARM loops on itself. PCM16 channel, loop, fastest attack, volume, pitch/LFO.
  std::uint32_t branch=0xeafffffe;std::memcpy(sys.memory.aram(),&branch,4);
  for(int n=0;n<128;++n){std::int16_t sample=(n%32-16)*1024;std::memcpy(sys.memory.aram()+0x1000+n*2,&sample,2);}
  w(aica::Aica::kArmRst,0);w(0x2800,0xf);w(4,0x1000);w(8,0);w(12,128);w(0x10,0x1f);w(0x14,0);w(0x24,0xf00);w(0x28,0x60);w(0x1c,0x1a5);w(0,0xc200);
  // A pending PVR render and an active TA context.
  pvr.write(pvr::Core::kRegBase+pvr::Core::kTaIspBase,0x1000,4);pvr.write(pvr::Core::kRegBase+pvr::Core::kTaListInit,0x80000000,4);
  const std::uint32_t words[8]={0x80000000,0,0,0,0,0,0,0};pvr.write_burst(pvr::Core::kFifoBase,words);
  // Maple pending controller reply; capture before DMA completes.
  pad->state.buttons=0xfffb;sys.memory.write32(0x0c002000,0x80000001);sys.memory.write32(0x0c002004,0x0c003000);sys.memory.write32(0x0c002008,0x01002009);sys.memory.write32(0x0c00200c,maple::kInput);
  bus.write(maple::Bus::kBase+4,0x0c002000,4);bus.write(maple::Bus::kBase+0x14,1,4);bus.write(maple::Bus::kBase+0x18,1,4);
  pvr.write(pvr::Core::kRegBase+pvr::Core::kStartRender,1,4);
  advance(5000);r0.word(0)=0xcafe;rtc.tick();
 }
};
static void req(bool v,const char* msg){if(!v)throw std::runtime_error(msg);std::cout<<"PASS "<<msg<<'\n';}
int main(){
 auto dir=std::filesystem::path("/tmp/ray40-device-test");std::filesystem::create_directories(dir);auto path=dir/"slot.r2state";
 Fixture x;x.setup();req(x.a.arm.enabled(),"ARM7 active");req(x.a.mixer.active_channels()>0,"PCM channel active");req(x.bus.mdst!=0,"Maple DMA pending");auto xc=x.codec();xc.save(path);
 Fixture y;auto yc=y.codec();yc.load(path);StateArchive a,b;xc.io(a);yc.io(b);req(a.data==b.data,"complete initial round trip byte identical");
 x.pcm.clear();y.pcm.clear();x.advance(400000);y.advance(400000);req(x.pcm==y.pcm,"continued audio samples byte identical");req(std::any_of(x.pcm.begin(),x.pcm.end(),[](auto v){return v!=0;}),"nonzero audio samples");req(x.bus.mdst==0 && y.bus.mdst==0,"Maple completion after restore");req(x.sys.memory.read32(0x0c003000)==y.sys.memory.read32(0x0c003000),"Maple DMA response identical");req(x.sys.holly.raised(holly::Irq::RenderDone)&&y.sys.holly.raised(holly::Irq::RenderDone),"PVR scheduled render completion");StateArchive c,d;xc.io(c);yc.io(d);req(c.data==d.data,"continued guest state byte identical");
 // Reject one-byte corruption and preserve live state.
 auto bad=dir/"corrupt.r2state";std::filesystem::copy_file(path,bad,std::filesystem::copy_options::overwrite_existing);{std::fstream f(bad,std::ios::in|std::ios::out|std::ios::binary);f.seekp(100);f.put('\x55');}
 bool rejected=false;try{yc.load(bad);}catch(...){rejected=true;}req(rejected,"corrupted state rejected");StateArchive e;yc.io(e);req(e.data==d.data,"rejected state leaves guest intact");
 req(std::filesystem::file_size(path.string()+".vmu")==maple::MemoryCard::kImageSize,"recovered VMU separate file");
}
