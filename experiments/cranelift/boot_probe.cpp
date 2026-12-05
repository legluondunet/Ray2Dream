// SPDX-License-Identifier: GPL-2.0-only
#include "boot_probe.h"
#include "direct_boot.hpp"
#include "dream/runtime/hle/bios.h"
#include <algorithm>
#include <cstring>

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
    std::vector<uint16_t> words(image.words);
    for(size_t i=0;i<words.size();++i)
        words[i]=uint16_t(static_cast<unsigned char>(original.boot[2*i]))|
            (uint16_t(static_cast<unsigned char>(original.boot[2*i+1]))<<8);
    const size_t limit=std::min<size_t>(1000000,words.size());
    std::unique_ptr<void,void(*)(void*)> report(
        api.discover(words.data(),words.size(),image.base,&image.entry,1,limit),api.plan_free);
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
        <<"\nrelocations_and_extra_seeds_not_applied=1\n";
    return 0;
}
}
