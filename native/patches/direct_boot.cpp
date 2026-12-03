// SPDX-License-Identifier: GPL-2.0-only
#include "direct_boot.hpp"
#include "editions.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>

#endif
namespace ray2dream {
namespace fs=std::filesystem;
using Bytes=std::vector<std::uint8_t>;
using Sector=std::array<std::uint8_t,2048>;
static void require(bool b,const char* msg) { if(!b) throw std::runtime_error(msg); }
// SHA-256, FIPS 180-4; one-shot, bounded input from the boot reader.
static std::string hash(const Bytes& data) {
    constexpr std::array<std::uint32_t,64> k={
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    std::array<std::uint32_t,8> h={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    Bytes msg=data;const auto bits=std::uint64_t(data.size())*8;msg.push_back(0x80);while(msg.size()%64!=56)msg.push_back(0);for(int i=7;i>=0;--i)msg.push_back(static_cast<std::uint8_t>(bits>>(8*i)));
    for(std::size_t offset=0;offset<msg.size();offset+=64){
        std::array<std::uint32_t,64> w{};
        for(unsigned i=0;i<16;++i)for(unsigned j=0;j<4;++j)w[i]=(w[i]<<8)|msg[offset+4*i+j];
        for(unsigned i=16;i<64;++i){auto x=w[i-15],y=w[i-2];w[i]=w[i-16]+(std::rotr(x,7)^std::rotr(x,18)^(x>>3))+w[i-7]+(std::rotr(y,17)^std::rotr(y,19)^(y>>10));}
        auto [a,b,c,d,e,f,g,t]=h;
        for(unsigned i=0;i<64;++i){auto v=t+(std::rotr(e,6)^std::rotr(e,11)^std::rotr(e,25))+((e&f)^(~e&g))+k[i]+w[i];auto u=(std::rotr(a,2)^std::rotr(a,13)^std::rotr(a,22))+((a&b)^(a&c)^(b&c));t=g;g=f;f=e;e=d+v;d=c;c=b;b=a;a=v+u;}
        h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=t;
    }
    const char* digits="0123456789abcdef";std::string s;for(auto v:h)for(int i=28;i>=0;i-=4)s+=digits[(v>>i)&15];return s;
}
static std::string field(const std::uint8_t* p,std::size_t n) {std::string s(reinterpret_cast<const char*>(p),n);while(!s.empty()&&(s.back()==' '||s.back()=='\0'))s.pop_back();return s;}
static std::string upper(std::string s) {for(auto& c:s)if(c>='a'&&c<='z')c=static_cast<char>(c-'a'+'A');return s;}
static Sector sector(dream::gdrom::Disc& d,std::uint32_t lba) {Sector s{};auto t=d.track_for(lba);require(t&&t->data&&d.read_user(lba,s.data()),"Cannot read GD-ROM data sector");return s;}
static Bytes extent(dream::gdrom::Disc& d,std::uint32_t lba,std::size_t size) {
    require(size>0&&size<=16*1024*1024,"Invalid ISO extent size");
    require(lba<600000 && (size+2047)/2048<=600000-lba,"Invalid ISO extent address");
    Bytes out;out.reserve(size);while(out.size()<size){auto s=sector(d,lba++);auto n=std::min(s.size(),size-out.size());out.insert(out.end(),s.begin(),s.begin()+n);}return out;
}
static std::uint32_t both32(const std::uint8_t* p) {std::uint32_t le=0,be=0;for(unsigned i=0;i<4;i++){le|=std::uint32_t(p[i])<<(8*i);be=(be<<8)|p[4+i];}require(le==be,"Inconsistent ISO9660 integer");return le;}
struct Record {std::uint32_t lba,size;bool dir;std::string name;};
static Record record(const std::uint8_t* p,std::size_t n) {
    require(n>=34&&p[0]>=34&&p[0]<=n&&p[32]>0&&33u+p[32]<=p[0],"Invalid ISO directory record");
    require(!(p[25]&128)&&p[26]==0&&p[27]==0&&p[1]==0,"Unsupported ISO extent layout");
    std::string name(reinterpret_cast<const char*>(p+33),p[32]);auto v=name.find(';');if(v!=std::string::npos)name.resize(v);
    return {both32(p+2),both32(p+10),bool(p[25]&2),upper(name)};
}
Original read_original(dream::gdrom::Disc& d) {
    const auto* hd=d.hd_track();require(hd&&hd->lba==45000&&d.type()==dream::gdrom::DiscType::GdRom,"Original GD-ROM high-density track required");
    const auto ip=extent(d,hd->lba,32768);require(std::memcmp(ip.data(),"SEGA SEGAKATANA",15)==0,"Invalid IP.BIN signature");
    const auto product=field(ip.data()+0x40,10),revision=field(ip.data()+0x4a,6),ip_hash=hash(ip),bootname=upper(field(ip.data()+0x60,16));
    const Edition* known=nullptr;for(const auto& e:editions)if(e.product==product&&e.revision==revision&&e.ip_sha256==ip_hash)known=&e;
    require(known&&bootname=="1ST_READ.BIN","Unsupported original IP.BIN or boot filename");
    Sector pvd{};bool found=false;for(unsigned i=16;i<64;i++){auto s=sector(d,hd->lba+i);if(std::memcmp(s.data()+1,"CD001",5)!=0)break;if(s[0]==1){pvd=s;found=true;break;}if(s[0]==255)break;}
    require(found&&pvd[128]==0&&pvd[129]==8&&pvd[130]==8&&pvd[131]==0,"Unsupported ISO9660 primary volume");
    const auto root=record(pvd.data()+156,pvd.size()-156);require(root.dir&&root.lba>=hd->lba,"Invalid absolute ISO root");
    const auto dir=extent(d,root.lba,root.size);const auto self=record(dir.data(),dir.size());require(self.dir&&self.lba==root.lba&&self.name==std::string(1,'\0'),"Invalid ISO root self record");
    Bytes boot;for(std::size_t p=0;p<dir.size();){if(!dir[p]){p=(p/2048+1)*2048;continue;}auto e=record(dir.data()+p,std::min(dir.size()-p,2048-p%2048));p+=dir[p];if(!e.dir&&e.name==bootname){require(boot.empty()&&e.size==known->boot_size&&e.lba>=hd->lba,"Unexpected or duplicate boot extent");boot=extent(d,e.lba,e.size);}}
    require(!boot.empty(),"1ST_READ.BIN not found in ISO root");require(identify(product,revision,hash(boot),ip_hash,boot.size())!=nullptr,"Unsupported original boot SHA256");
    Original o;o.boot.assign(boot.begin(),boot.end());o.region=known->region;auto& c=o.config;c.product=product;c.region=o.region=="JAP"?"Japan":o.region=="EUR"?"Europe":"USA";c.id=o.region=="JAP"?"ray2dream_jap":"ray2dream_usa";c.title=o.region=="JAP"?"RAYMAN THE GREAT ESCAPE":"RAYMAN 2 THE GREAT ESCAPE";c.load_address=c.entry=0x8c010000;c.link_address=0x0c010000;
    const std::uint32_t shift=o.region=="JAP"?0xac0:0;
    for(auto r: {dream::translator::Relocation{0x0c0e3974-shift,0x34,0x8c000000,{0x8c000000}},dream::translator::Relocation{0x0c0e38e0-shift,0x3c,0x8c000100,{0x8c000100}},dream::translator::Relocation{0x0c0e38e0-shift,0x3c,0x8c000400,{0x8c000400}},dream::translator::Relocation{0x0c0e3918-shift,0x60,0x8c000600,{0x8c000600}}})c.relocations.push_back(r);
    if(o.region!="JAP")c.extra_functions={0x0c01d532,0x0c038d20,0x0c0e618e,0x0c0e6198,0x0c0e6260,0x0c0e6272,0x0c0e6276,0x0c0e6292};
    return o;
}
fs::path find_chd(const fs::path& directory){fs::path found;for(const auto& e:fs::directory_iterator(directory)){if(e.is_regular_file()&&upper(e.path().extension().string())==".CHD"){require(found.empty(),"Multiple CHDs beside Ray2Dream; specify --disc");found=e.path();}}require(!found.empty(),"Place one original Rayman 2 CHD beside Ray2Dream or specify --disc");return found;}
fs::path executable_dir(){
#ifdef _WIN32
    std::wstring s(32768,L'\0');DWORD n=GetModuleFileNameW(nullptr,s.data(),static_cast<DWORD>(s.size()));require(n>0&&n<s.size(),"Cannot locate Ray2Dream executable");s.resize(n);return fs::path(s).parent_path();
#else
    return fs::read_symlink("/proc/self/exe").parent_path();
#endif
}
static fs::path envpath(const char* key,const fs::path& fallback={}) {const char* v=std::getenv(key);return v&&*v?fs::path(v):fallback;}
Paths storage_paths(const fs::path& directory){if(fs::is_regular_file(directory/"portable.txt"))return {directory,directory,directory/"state"};
#ifdef _WIN32
    auto app=envpath("APPDATA"),local=envpath("LOCALAPPDATA");require(!app.empty()&&!local.empty(),"APPDATA/LOCALAPPDATA missing");return {app/"Ray2Dream",local/"Ray2Dream",local/"Ray2Dream"/"state"};
#else
    auto home=envpath("HOME");require(!home.empty(),"HOME missing");auto xdg=[&](const char* k,const fs::path& fallback){auto p=envpath(k,fallback);return p.is_absolute()?p:fallback;};return {xdg("XDG_CONFIG_HOME",home/".config")/"ray2dream",xdg("XDG_DATA_HOME",home/".local/share")/"ray2dream",xdg("XDG_STATE_HOME",home/".local/state")/"ray2dream"};
#endif
}
}
