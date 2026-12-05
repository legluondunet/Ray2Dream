// SPDX-License-Identifier: GPL-2.0-only
#include "boot_probe.h"
#include "direct_boot.hpp"
#include "dream/runtime/hle/bios.h"
#include <algorithm>
#include <cstring>
#include <set>

namespace ray2dream::cranelift {
static BootImage validate_image(std::span<const char> bytes,uint32_t base,uint32_t entry){
    constexpr uint32_t ram_base=0x8c000000;
    constexpr uint32_t min_base=0x8c010000;
    if(base<min_base||(base&1u)||(entry&1u)||entry<base||bytes.empty()||(bytes.size()&1u)||
        bytes.size()>mem::DcMemory::kRamSize||uint64_t(base-ram_base)+bytes.size()>mem::DcMemory::kRamSize||
        uint64_t(entry-base)+2>bytes.size())
        throw std::runtime_error("invalid boot image or entry address");
    return {base,entry,bytes.size()/2};
}
BootImage load_boot_image(System& sys,hle::Bios& bios,std::span<const char> bytes,
    uint32_t base,uint32_t entry){
    const auto image=validate_image(bytes,base,entry);
    bios.setup_boot(entry);
    std::memcpy(sys.memory.ram()+(base-0x8c000000u),bytes.data(),bytes.size());
    return image;
}
BootPlanConfig boot_plan_config(const dream::translator::GameConfig& cfg,const BootImage& image){
    constexpr uint32_t ram_base=0x8c000000;
    constexpr uint32_t ram_end=ram_base+mem::DcMemory::kRamSize;
    if(cfg.load_address!=image.base||cfg.entry!=image.entry||(cfg.link_address&1u)||
        !image.words||image.words>mem::DcMemory::kRamSize/2||
        image.base<ram_base||(image.base&1u)||(image.entry&1u)||image.entry<image.base||
        uint64_t(image.base)+image.words*2>ram_end||
        uint64_t(image.entry-image.base)/2>=image.words)
        throw std::runtime_error("invalid boot plan metadata");
    const uint64_t bytes=image.words*2;
    const auto link_offset=[&](uint32_t addr,uint64_t size){
        if(addr<cfg.link_address||(addr&1u)||uint64_t(addr-cfg.link_address)+size>bytes)
            throw std::runtime_error("edition source outside original boot image");
        return addr-cfg.link_address;
    };
    BootPlanConfig out;
    std::set<uint32_t> seeds{image.entry};
    for(uint32_t addr:cfg.extra_functions)
        seeds.insert(image.base+link_offset(addr,2));
    out.seeds.assign(seeds.begin(),seeds.end());
    for(const auto& r:cfg.relocations){
        if(!r.size||(r.size&1u)||(r.dest&1u)||r.dest<ram_base||
            uint64_t(r.dest)+r.size>ram_end)
            throw std::runtime_error("invalid edition relocation range");
        (void)link_offset(r.source,r.size);
        const uint64_t end=uint64_t(r.dest)+r.size;
        if(uint64_t(r.dest)<uint64_t(image.base)+bytes&&image.base<end)
            throw std::runtime_error("relocation overlaps main boot image");
        if(uint64_t(r.dest)<hle::Bios::kHookGd2+2u&&hle::Bios::kHookSystem<end)
            throw std::runtime_error("relocation overlaps BIOS HLE entry points");
        for(const auto& old:out.relocations)
            if(uint64_t(r.dest)<uint64_t(old.base)+old.words*2&&old.base<end)
                throw std::runtime_error("overlapping edition relocation ranges");
        for(uint32_t seed:r.entries)
            if((seed&1u)||seed<r.dest||uint64_t(seed)>=end)
                throw std::runtime_error("relocation entry outside its range");
        out.relocations.push_back({r.dest,r.size/2});
    }
    return out;
}
void prepare_boot_plan(MultiPlan& plan,System& sys,const BootImage& image,const BootPlanConfig& cfg){
    plan.add_range(image.base,image.words,std::min<size_t>(1000000,image.words));
    for(const auto& r:cfg.relocations)
        plan.add_range(r.base,r.words,std::min<size_t>(1000000,r.words));
    plan.prepare(sys,image.base,cfg.seeds);
}
int inspect_original(Api& api,const std::filesystem::path& path){
    auto ext=path.extension().string();
    for(auto& c:ext)if(c>='A'&&c<='Z')c=char(c-'A'+'a');
    if(ext!=".chd"||!std::filesystem::is_regular_file(path))
        throw std::runtime_error("original CHD file required");
    std::string err;
    auto disc=gdrom::open_disc(path,err);
    if(!disc)throw std::runtime_error(err);
    auto original=ray2dream::read_original(*disc);
    const auto image=validate_image(original.boot,original.config.load_address,original.config.entry);
    const auto config=boot_plan_config(original.config,image);
    std::vector<uint16_t> words(image.words);
    for(size_t i=0;i<words.size();++i)
        words[i]=uint16_t(static_cast<unsigned char>(original.boot[2*i]))|
            (uint16_t(static_cast<unsigned char>(original.boot[2*i+1]))<<8);
    const size_t limit=std::min<size_t>(1000000,words.size());
    std::unique_ptr<void,void(*)(void*)> report(
        api.discover(words.data(),words.size(),image.base,config.seeds.data(),config.seeds.size(),limit),api.plan_free);
    if(!report)throw std::runtime_error("original verified, static discovery incomplete or rejected");
    const auto n=api.plan_count(report.get());
    if(n==0||n>4*limit)throw std::runtime_error("invalid discovery report size");
    std::vector<DiscoveryEntry> entries(n);
    if(api.plan_copy(report.get(),entries.data(),entries.size())!=0)
        throw std::runtime_error("cannot copy discovery report");
    std::array<size_t,5> counts{};
    for(const auto& e:entries){
        if(e.kind>=counts.size())throw std::runtime_error("invalid discovery report kind");
        ++counts[e.kind];
    }
    std::cout<<"edition="<<original.region<<" boot_bytes="<<original.boot.size()
        <<"\nentry=0x"<<std::hex<<image.entry<<std::dec
        <<"\nblocks="<<counts[0]<<" external="<<counts[1]<<" indirect="<<counts[2]
        <<" unsupported="<<counts[3]<<" runtime_controls="<<counts[4]
        <<"\nanalysis_only=1 original_data_written=0 compiled_blocks=0"
        <<"\nmain_seeds="<<config.seeds.size()<<" relocation_ranges="<<config.relocations.size()
        <<"\nrelocations_not_executed=1\n";
    return 0;
}
}
