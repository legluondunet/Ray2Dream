#pragma once
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace ray2dream {
// Diagnostic only. Observe repeated, explicitly labelled guest states; never write guest RAM.
// A candidate is a stable byte/word in every sample of each mode with different values between modes.
class AspectProbe {
    struct Sample {
        std::vector<std::uint8_t> value, stable;
        unsigned count=0;
    };
    std::array<Sample,2> modes_{};
    std::size_t size_=0;
    std::vector<std::vector<std::uint8_t>> samples_;
    unsigned labels_=0;
    // The F2 label is only a hint: the screenshot is the ground truth.
    // A bit set in mask means that sample had the second distinct value.
    template<class T,class Read> bool pattern(std::size_t i, Read read,T& a,T& b,unsigned& mask,unsigned& errors) const {
        a=read(samples_[0],i); b=a; mask=0;
        for(unsigned j=1;j<samples_.size();++j) {
            T v=read(samples_[j],i);
            if(v==a) continue;
            if(b==a) b=v;
            if(v!=b) return false;
            mask|=1u<<j;
        }
        unsigned n=unsigned(samples_.size()), k=unsigned(std::popcount(mask));
        if(k<2 || n-k<2) return false;
        unsigned d=unsigned(std::popcount(mask^labels_));
        errors=d<n-d?d:n-d;
        return errors<=2;
    }
    void report_patterns(FILE* f) const {
        unsigned n=unsigned(samples_.size());
        if(n<4) return;
        std::fprintf(f,"Independent two-value patterns: sample count=%u F2 wide mask=%03x; bit 0 = sample 01. First value is sample 01.\n",n,labels_);
        constexpr unsigned cap=32768;
        std::array<unsigned,3> flags{},words{};
        for(std::size_t i=0;i<size_;++i) {
            std::uint8_t a,b; unsigned mask,err;
            if(pattern(i,[](const auto& v,std::size_t k){return v[k];},a,b,mask,err) && a<=3 && b<=3) {
                if(flags[err]++<cap) std::fprintf(f,"pattern flag 0x%08x %u %u mask=%03x errors=%u\n",unsigned(0x0c000000+i),unsigned(a),unsigned(b),mask,err);
            }
        }
        for(std::size_t i=0;i+3<size_;i+=4) {
            std::uint32_t a,b; unsigned mask,err;
            if(pattern(i,word,a,b,mask,err)) {
                if(words[err]++<cap) std::fprintf(f,"pattern word 0x%08x %08x %08x mask=%03x errors=%u\n",unsigned(0x0c000000+i),a,b,mask,err);
            }
        }
        for(unsigned e=0;e<3;++e) std::fprintf(f,"Pattern totals errors=%u flags=%u words=%u (cap %u per list)\n",e,flags[e],words[e],cap);
    }
    // A setting can be a bit in a changing byte or an enum outside 0..3.
    // Record independent bit patterns, including the first sample value, without RAM dumps.
    void report_bits(FILE* f) const {
        const unsigned n=unsigned(samples_.size());
        if(n<4) return;
        constexpr unsigned cap=65536;
        std::array<unsigned,3> counts{};
        for(std::size_t i=0;i<size_;++i) {
            unsigned changed=0;
            const unsigned first=samples_[0][i];
            for(unsigned j=1;j<n;++j) changed|=first^samples_[j][i];
            while(changed) {
                unsigned bit=std::countr_zero(changed), flag=1u<<bit, mask=0;
                changed&=changed-1;
                for(unsigned j=0;j<n;++j) if(samples_[j][i]&flag) mask|=1u<<j;
                unsigned k=std::popcount(mask);
                if(k<2 || n-k<2) continue;
                unsigned d=std::popcount(mask^labels_), err=d<n-d?d:n-d;
                if(err>2) continue;
                if(counts[err]++<cap) std::fprintf(f,"bit 0x%08x %u setmask=%03x errors=%u\n",unsigned(0x0c000000+i),bit,mask,err);
            }
        }
        for(unsigned e=0;e<3;++e) std::fprintf(f,"Bit totals errors=%u count=%u cap=%u\n",e,counts[e],cap);
    }
    static std::uint32_t word(const std::vector<std::uint8_t>& v,std::size_t i) {
        return std::uint32_t(v[i]) | (std::uint32_t(v[i+1])<<8) |
               (std::uint32_t(v[i+2])<<16) | (std::uint32_t(v[i+3])<<24);
    }
    bool different(std::size_t i) const {
        return modes_[0].stable[i] && modes_[1].stable[i] && modes_[0].value[i]!=modes_[1].value[i];
    }
    bool stable_word(std::size_t i) const {
        for(unsigned j=0;j<4;++j) if(!modes_[0].stable[i+j] || !modes_[1].stable[i+j]) return false;
        return true;
    }
public:
    unsigned count(bool wide) const { return modes_[wide].count; }
    unsigned sample_count() const { return unsigned(samples_.size()); }
    void record(bool wide,const std::uint8_t* ram,std::size_t n) {
        if(!ram || !n || (size_ && n!=size_) || samples_.size()>=12) return;
        if(wide) labels_|=1u<<samples_.size();
        samples_.emplace_back(ram,ram+n);
        size_=n; auto& m=modes_[wide];
        if(!m.count) { m.value.assign(ram,ram+n); m.stable.assign(n,1); }
        else for(std::size_t i=0;i<n;++i) if(m.value[i]!=ram[i]) m.stable[i]=0;
        ++m.count;
    }
    bool candidate(std::size_t i) const {
        return i<size_ && count(false)>=2 && count(true)>=2 && different(i);
    }
    void report(FILE* f) const {
        if(!f) return;
        std::fprintf(f,"Ray2Dream aspect probe: samples 4:3=%u 16:9=%u\n",count(false),count(true));
        report_patterns(f);
        report_bits(f);
        if(count(false)<2 || count(true)<2) {std::fprintf(f,"Need at least two samples of each setting.\n"); return;}
        constexpr unsigned limit=32768;
        std::size_t bytes=0, words=0, discrete=0;
        // First list low-valued integer flags (including unaligned single bytes), then other words.
        for(std::size_t i=0;i<size_;++i) if(different(i)) {
            ++bytes; auto a=modes_[0].value[i],b=modes_[1].value[i];
            if(a<=3 && b<=3) {
                if(discrete<limit) std::fprintf(f,"flag 0x%08x %u %u\n",unsigned(0x0c000000+i),unsigned(a),unsigned(b));
                ++discrete;
            }
        }
        for(std::size_t i=0;i+3<size_;i+=4) if(stable_word(i)) {
            auto a=word(modes_[0].value,i),b=word(modes_[1].value,i);
            if(a!=b) {
                if(words<limit) std::fprintf(f,"word 0x%08x %08x %08x\n",unsigned(0x0c000000+i),a,b);
                ++words;
            }
        }
        std::fprintf(f,"Totals: %zu stable changed bytes, %zu low-valued flags, %zu stable changed aligned words. Per-list cap %u.\n",bytes,discrete,words,limit);
    }
};
}
