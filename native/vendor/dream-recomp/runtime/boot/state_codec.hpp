// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "dream/runtime/state_archive.h"
#include "dream/runtime/fenv.h"
#include <filesystem>
#include <fstream>
#include <array>
#include <cstdio>
#include <system_error>
namespace dream {
// Serialize only guest state, never callbacks, host handles, references or native stacks.
struct StateCodec {
    System& s; hle::Bios& bios; pvr::Core& p; sh4::Dmac& dmac;
    holly::SysBlock& sb; holly::G2Dma& g2; maple::Bus& bus;
    maple::Controller& pad; maple::MemoryCard* card; aica::Aica& a;
    aica::Rtc& rtc; std::array<mem::RegisterFile*,7> regs;
    std::uint64_t game_id;
    void io(StateArchive& ar) {
        ar.pod(s.ctx);
        auto& m=s.memory;
        ar.raw(m.ram(),m.kRamSize); ar.raw(m.vram(),m.kVramSize); ar.raw(m.aram(),m.kAramSize);
        ar.raw(m.bios(),m.kBiosSize); ar.raw(m.flash(),m.kFlashSize); ar.raw(m.ocram_.get(),m.kOcramSize);
        ar.fields(m.sq_,m.qacr_,m.ccn_,m.tra,m.expevt,m.intevt);
        auto& q=s.sched; ar.pod(q.now_);
        std::uint64_t n=q.events_.size(); ar.pod(n);
        if(n!=q.events_.size()) throw std::runtime_error("scheduler layout mismatch");
        for(auto& ev:q.events_) { auto id=state_hash(ev.name.data(),ev.name.size()), expected=id; ar.pod(id); if(id!=expected) throw std::runtime_error("scheduler event mismatch"); ar.pod(ev.deadline); }
        auto& t=s.tmu; ar.fields(t.tcor_,t.tcr_mode_,t.tcr_,t.tstr_,t.tocr_,t.shift_,t.running_,t.base_);
        auto& i=s.intc; ar.fields(i.ipra,i.iprb,i.iprc,i.icr,i.pending_);
        auto& h=s.holly; ar.fields(h.istnrm,h.istext,h.isterr,h.iml2nrm,h.iml2ext,h.iml2err,h.iml4nrm,h.iml4ext,h.iml4err,h.iml6nrm,h.iml6ext,h.iml6err);
        auto& v=s.spg; ar.fields(v.spg_hblank_int,v.spg_vblank_int,v.spg_control,v.spg_hblank,v.spg_load,v.spg_vblank,v.spg_width,v.vclk_full_,v.line_cycles_,v.scanline_,v.vsync_,v.fieldnum_,v.frames_);
        ar.fields(bios.lang_,bios.region_,bios.broadcast_,bios.gd_);
        ar.fields(p.regs_,p.fifo_buf_,p.fifo_fill_,p.seen_ta_data_,p.active_ta_base_,p.active_ta_valid_,p.yuv_mb_,p.yuv_fill_,p.yuv_index_);
        ar.fields(p.ta.lists,p.ta.current_list,p.ta.state_,p.ta.pending_v64_); ar.vec(p.ta.stream);
        std::uint64_t contexts=p.ta_contexts_.size(); ar.pod(contexts); if(contexts>256) throw std::runtime_error("too many TA contexts");
        if(ar.reading) { p.ta_contexts_.clear(); for(std::uint64_t j=0;j<contexts;++j) { std::uint32_t key=0; ar.pod(key); auto& c=p.ta_contexts_[key]; ar.vec(c.stream); ar.pod(c.lists); } }
        else for(auto& [key,c]:p.ta_contexts_) { auto k=key; ar.pod(k); ar.vec(c.stream); ar.pod(c.lists); }
        ar.fields(dmac.ch_,dmac.dmaor_,sb.regs_,g2.regs_);
        for(auto* r:regs) ar.vec(r->regs_,1024);
        ar.fields(bus.mdstar,bus.mdtsel,bus.mden,bus.mdst,bus.msys,bus.mshtcl,bus.mdapro,bus.mmsel,bus.trigger_pending_reset_);
        std::uint64_t pending=bus.out_.size(); ar.pod(pending); if(pending>4096) throw std::runtime_error("too many Maple replies");
        if(ar.reading) bus.out_.resize(static_cast<std::size_t>(pending));
        for(auto& r:bus.out_) { ar.pod(r.addr); ar.vec(r.words,65536); }
        ar.pod(pad.state);
        bool card_present=card!=nullptr; const bool expected_card=card_present; ar.pod(card_present);
        if(card_present!=expected_card) throw std::runtime_error("VMU configuration mismatch");
        if(card) ar.raw(card->flash_.data(),::dream::maple::MemoryCard::kImageSize);
        ar.fields(a.regs_,a.timer_step_,a.timer_left_,a.last_left,a.last_right);
        auto& arm=a.arm; ar.fields(arm.r_,arm.n_flag_,arm.z_flag_,arm.c_flag_,arm.v_flag_,arm.irq_enable_,arm.fiq_enable_,arm.enabled_,arm.mode_,arm.ticks_,arm.aica_interr_,arm.e68k_out_,arm.aica_reg_l_,arm.e68k_reg_l_,arm.e68k_reg_m_);
        a.mixer.state_io(ar); ar.fields(rtc.seconds_,rtc.enable_);
        ar.finish();
    }
    void save(const std::filesystem::path& path) {
        StateArchive ar; ar.data.reserve(32u<<20); io(ar);
        const std::array<std::uint64_t,4> hdr={0x3034545344325252ull,game_id,ar.data.size(),state_hash(ar.data.data(),ar.data.size())};
        std::filesystem::create_directories(path.parent_path()); auto tmp=path; tmp+=".tmp";
        try { std::ofstream out(tmp,std::ios::binary|std::ios::trunc); out.write(reinterpret_cast<const char*>(hdr.data()),sizeof(hdr)); out.write(reinterpret_cast<const char*>(ar.data.data()),static_cast<std::streamsize>(ar.data.size())); out.close(); if(!out) throw std::runtime_error("cannot write state"); std::filesystem::rename(tmp,path); }
        catch(...) { std::error_code ec; std::filesystem::remove(tmp,ec); throw; }
    }
    void load(const std::filesystem::path& path) {
        std::ifstream in(path,std::ios::binary); std::array<std::uint64_t,4> hdr{}; in.read(reinterpret_cast<char*>(hdr.data()),sizeof(hdr));
        if(!in || hdr[0]!=0x3034545344325252ull || hdr[1]!=game_id || hdr[2]>StateArchive::limit || hdr[2]<26u*1024u*1024u) throw std::runtime_error("incompatible or missing state");
        StateArchive ar; ar.reading=true; ar.data.resize(static_cast<std::size_t>(hdr[2])); in.read(reinterpret_cast<char*>(ar.data.data()),static_cast<std::streamsize>(ar.data.size()));
        if(!in || in.peek()!=std::char_traits<char>::eof() || state_hash(ar.data.data(),ar.data.size())!=hdr[3]) throw std::runtime_error("invalid state checksum or size");
        // Transactional recovery if a schema/layout check fails during deserialization.
        StateArchive backup; io(backup);
        try {
            io(ar);
            if(s.ctx.pc==0 || (s.ctx.pc&1u) || s.sched.now()>s.ctx.cycles) throw std::runtime_error("invalid guest context");
            // A load branches the VMU timeline too. Restore a separate disk image so that game
            // saves remain functional but never overwrite the user's current normal VMU.
            if(card) {
                auto recovered=path; recovered+=".vmu";
                auto tmp=recovered; tmp+=".tmp";
                const auto old_path=card->path_;
                try {
                    std::ofstream out(tmp,std::ios::binary|std::ios::trunc);
                    out.write(reinterpret_cast<const char*>(card->flash_.data()),::dream::maple::MemoryCard::kImageSize);
                    out.close(); if(!out) throw std::runtime_error("cannot write recovered VMU");
                    std::filesystem::rename(tmp,recovered);
                    card->path_=recovered.string();
                } catch(...) {
                    card->path_=old_path; std::error_code ec;std::filesystem::remove(tmp,ec);throw;
                }
            }
        } catch(...) { backup.reading=true; backup.pos=0; io(backup); throw; }
        fenv::apply(fenv::from_fpscr(s.ctx.fpscr));
    }
};
}
