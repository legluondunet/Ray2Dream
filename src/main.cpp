// SPDX-License-Identifier: GPL-2.0-only
#include <libchdr/chd.h>
#include "editions.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/sha.h>
#endif
namespace fs=std::filesystem;
using Bytes=std::vector<uint8_t>;
using Sector=std::array<uint8_t,2048>;
static void require(bool b,const std::string& msg){if(!b)throw std::runtime_error(msg);}
static std::string hex(const uint8_t* p,size_t n){std::ostringstream s;for(size_t i=0;i<n;++i)s<<std::hex<<std::setw(2)<<std::setfill('0')<<unsigned(p[i]);return s.str();}
static std::string sha256(const Bytes& data){std::array<uint8_t,32> h{};
#ifdef _WIN32
 BCRYPT_ALG_HANDLE alg=nullptr;require(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0,"SHA256 provider failed");auto rc=BCryptHash(alg,nullptr,0,const_cast<PUCHAR>(data.data()),static_cast<ULONG>(data.size()),h.data(),static_cast<ULONG>(h.size()));BCryptCloseAlgorithmProvider(alg,0);require(rc>=0,"SHA256 failed");
#else
 require(SHA256(data.data(),data.size(),h.data())!=nullptr,"SHA256 failed");
#endif
 return hex(h.data(),h.size());}
static uint32_t le32(const uint8_t* p){return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);}
static uint32_t be32(const uint8_t* p){return uint32_t(p[3])|(uint32_t(p[2])<<8)|(uint32_t(p[1])<<16)|(uint32_t(p[0])<<24);}
static uint32_t both32(const uint8_t* p){auto x=le32(p);require(x==be32(p+4),"ISO9660 inconsistent integer");return x;}
static std::string field(const uint8_t* p,size_t n){std::string s(reinterpret_cast<const char*>(p),n);while(!s.empty()&&(s.back()==' '||s.back()=='\0'))s.pop_back();for(char& c:s)if(static_cast<unsigned char>(c)<32)c='?';return s;}
static std::string upper(std::string s){for(char& c:s)if(c>='a'&&c<='z')c-=32;return s;}
static void save(const fs::path& p,const Bytes& data){std::ofstream f(p,std::ios::binary);require(bool(f),"cannot create output");f.write(reinterpret_cast<const char*>(data.data()),data.size());require(bool(f),"cannot write output");}
struct Track{uint64_t frame,start,count;std::string type,metadata;};
class Disc{
 std::unique_ptr<chd_file,decltype(&chd_close)> chd{nullptr,chd_close}; Bytes hunk;uint32_t cached=UINT32_MAX;const chd_header* head=nullptr;
public:
 std::vector<Track> tracks;
 explicit Disc(const fs::path& path){chd_file* raw=nullptr;auto err=chd_open(path.u8string().c_str(),CHD_OPEN_READ,nullptr,&raw);require(err==CHDERR_NONE,std::string("CHD open: ")+chd_error_string(err));chd.reset(raw);head=chd_get_header(raw);require(head&&head->hunkbytes&&head->hunkbytes%2448==0&&head->hunkbytes<=16*1024*1024,"unsupported CD hunk layout");hunk.resize(head->hunkbytes);uint64_t physical=0,logical=0;
  for(uint32_t i=0;i<99;++i){char m[1024]{};uint32_t len=0;uint32_t tag=0;uint8_t flags=0;err=chd_get_metadata(raw,GDROM_TRACK_METADATA_TAG,i,m,sizeof(m)-1,&len,&tag,&flags);if(err==CHDERR_METADATA_NOT_FOUND)err=chd_get_metadata(raw,GDROM_OLD_METADATA_TAG,i,m,sizeof(m)-1,&len,&tag,&flags);if(err==CHDERR_METADATA_NOT_FOUND)break;require(err==CHDERR_NONE,"cannot read GD-ROM metadata");require(len<sizeof(m),"oversized metadata");std::map<std::string,std::string> fields;std::istringstream ss(m);std::string w;while(ss>>w){auto p=w.find(':');if(p!=std::string::npos)fields[w.substr(0,p)]=w.substr(p+1);}auto num=[&](const char* k){return std::stoull(fields.at(k));};auto frames=num("FRAMES"),pad=num("PAD"),pre=num("PREGAP"),post=num("POSTGAP");auto in=(fields.at("PGTYPE").rfind("V",0)==0)?pre:0;require(num("TRACK")==i+1&&frames>0&&frames<=600000&&pre<=600000&&in<=frames&&pad<=frames-in&&post==0,"unsupported GD-ROM metadata");tracks.push_back({physical+in,logical+pre,frames-in-pad,fields.at("TYPE"),m});physical+=(frames+3)/4*4;logical+=pre+frames-in;require(logical<=600000&&physical<=600400,"invalid GD-ROM size");}
  require(tracks.size()>=3,"GD-ROM track metadata missing");require(tracks[2].start==45000,"unexpected high-density start (expected LBA 45000)");}
 std::string digest()const{return hex(head->sha1,20);}std::string raw_digest()const{return hex(head->rawsha1,20);}
 Sector sector(uint64_t lba){auto it=std::find_if(tracks.begin(),tracks.end(),[&](const Track& t){return lba>=t.start&&lba-t.start<t.count;});require(it!=tracks.end(),"LBA not in stored data track: "+std::to_string(lba));size_t off=0;if(it->type=="MODE1_RAW"||it->type=="MODE1/2352")off=16;else require(it->type=="MODE1"||it->type=="MODE1/2048","unsupported data sector type: "+it->type);uint64_t frame=it->frame+lba-it->start;uint64_t byte=frame*2448;require(byte+2448<=head->logicalbytes,"CHD frame outside logical size");uint32_t index=uint32_t(byte/head->hunkbytes);if(index!=cached){require(chd_read(chd.get(),index,hunk.data())==CHDERR_NONE,"CHD decompression failed");cached=index;}Sector s;std::memcpy(s.data(),hunk.data()+byte%head->hunkbytes+off,s.size());return s;}
 Bytes read(uint64_t lba,uint32_t bytes){require(bytes<=128*1024*1024,"requested extent too large");Bytes data;data.reserve(bytes);while(data.size()<bytes){auto s=sector(lba++);size_t n=std::min(s.size(),bytes-data.size());data.insert(data.end(),s.begin(),s.begin()+n);}return data;}
};
struct Entry{uint32_t extent,size;bool dir;std::string name;};
static Entry record(const uint8_t* p,size_t available){require(available>=34&&p[0]>=34&&p[0]<=available&&33u+p[32]<=p[0],"invalid ISO directory record");require(!(p[25]&128)&&p[26]==0&&p[27]==0&&p[1]==0,"multi-extent/interleaved/XAR records unsupported");std::string name(reinterpret_cast<const char*>(p+33),p[32]);auto ver=name.find(';');if(ver!=std::string::npos)name.resize(ver);return {both32(p+2),both32(p+10),bool(p[25]&2),name};}
static void walk(Disc& d,const Entry& dir,uint64_t bias,const std::string& prefix,std::vector<Entry>& out,std::set<uint32_t>& visited,unsigned depth){require(depth<=32&&dir.size<=16*1024*1024,"directory too large or deep");if(!visited.insert(dir.extent).second)return;auto b=d.read(bias+dir.extent,dir.size);for(size_t p=0;p<b.size();){if(!b[p]){p=(p/2048+1)*2048;continue;}auto e=record(b.data()+p,std::min(b.size()-p,2048-p%2048));p+=b[p];if(e.name==std::string(1,'\0')||e.name==std::string(1,'\1'))continue;require(e.name.find_first_of("\r\n\t")==std::string::npos,"unsafe ISO name");e.name=prefix+e.name;require(out.size()<100000,"too many entries");out.push_back(e);if(e.dir)walk(d,e,bias,e.name+"/",out,visited,depth+1);}}
static void probe(const fs::path& input,const fs::path& output){Disc d(input);auto start=d.tracks[2].start;auto ip=d.read(start,32768);require(std::memcmp(ip.data(),"SEGA SEGAKATANA",15)==0,"Dreamcast IP.BIN signature not found");auto boot=field(ip.data()+0x60,16);require(!boot.empty(),"empty boot filename");Sector pvd{};bool found=false;for(unsigned i=16;i<64;++i){auto s=d.sector(start+i);if(std::memcmp(s.data()+1,"CD001",5)!=0)break;if(s[0]==1){pvd=s;found=true;break;}if(s[0]==255)break;}require(found,"ISO9660 PVD not found");require(pvd[128]==0&&pvd[129]==8&&pvd[130]==8&&pvd[131]==0,"unsupported ISO block size");auto root=record(pvd.data()+156,pvd.size()-156);require(root.dir,"invalid ISO root");
 std::vector<Entry> entries;uint64_t bias=0;std::string reason;bool ok=false;for(auto candidate:{uint64_t(0),start}){try{std::vector<Entry> tmp;std::set<uint32_t> seen;auto s=d.sector(candidate+root.extent);require(s[0]>=34&&s[32]==1&&s[33]==0&&both32(s.data()+2)==root.extent,"root self record mismatch");walk(d,root,candidate,"",tmp,seen,0);require(std::any_of(tmp.begin(),tmp.end(),[&](const Entry& e){return !e.dir&&upper(e.name)==upper(boot);}),"boot file not found");entries=std::move(tmp);bias=candidate;ok=true;break;}catch(const std::exception& e){reason=e.what();}}require(ok,"ISO directory read failed: "+reason);auto it=std::find_if(entries.begin(),entries.end(),[&](const Entry& e){return !e.dir&&upper(e.name)==upper(boot);});auto executable=d.read(bias+it->extent,it->size);require(!executable.empty(),"empty boot file");const auto ip_hash=sha256(ip),boot_hash=sha256(executable);const auto* edition=ray2dream::identify(field(ip.data()+0x40,10),field(ip.data()+0x4a,6),boot_hash,ip_hash,executable.size());require(!fs::exists(output),"output directory already exists (choose a new path)");fs::create_directories(output);save(output/"IP.BIN",ip);save(output/"BOOT.BIN",executable);std::ofstream report(output/"report.txt");require(bool(report),"cannot create report");report<<"Ray2Dream CHD Probe 0.2 (experimental)\nCHD logical SHA1 (header, not verified): "<<d.digest()<<"\nCHD raw SHA1 (header, not verified): "<<d.raw_digest()<<"\nProduct: "<<field(ip.data()+0x40,10)<<"\nVersion: "<<field(ip.data()+0x4a,6)<<"\nRegion flags: "<<field(ip.data()+0x30,8)<<"\nTitle: "<<field(ip.data()+0x80,128)<<"\nBoot file: "<<boot<<"\nISO extent bias: "<<bias<<"\nIP.BIN SHA256: "<<ip_hash<<"\nBOOT.BIN SHA256: "<<boot_hash<<"\nBOOT.BIN bytes: "<<executable.size()<<"\nEdition identity: "<<(edition?edition->region:std::string_view("UNKNOWN"))<<"\n";for(const auto& t:d.tracks)report<<t.metadata<<" LBA:"<<t.start<<" CHD_FRAME:"<<t.frame<<"\n";report<<"\nISO9660 files (size, LBA, name)\n";for(const auto& e:entries)report<<(e.dir?"DIR":"FILE")<<"\t"<<e.size<<"\t"<<bias+e.extent<<"\t"<<e.name<<"\n";report.flush();require(bool(report),"report write failed");std::cout<<"OK: "<<output.string()<<"\n";}
int main(int argc,char** argv){try{if(argc!=3){std::cerr<<"Usage: Ray2DreamCHDProbe <disc.chd> <new-output-directory>\n";return 2;}probe(fs::u8path(argv[1]),fs::u8path(argv[2]));return 0;}catch(const std::exception& e){std::cerr<<"ERROR: "<<e.what()<<"\n";return 1;}}
