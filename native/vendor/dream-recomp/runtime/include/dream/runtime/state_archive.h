// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
#include <type_traits>
#include <stdexcept>
#include <limits>
namespace dream {
class StateArchive {
public:
    std::vector<std::uint8_t> data;
    std::size_t pos=0;
    bool reading=false;
    static constexpr std::size_t limit=128u<<20;
    void raw(void* p, std::size_t n) {
        if(n>limit || pos>limit-n) throw std::runtime_error("state size limit");
        if(reading) { if(pos+n>data.size()) throw std::runtime_error("truncated state"); if(n) std::memcpy(p,data.data()+pos,n); }
        else { const auto* b=static_cast<const std::uint8_t*>(p); if(n) data.insert(data.end(),b,b+n); }
        pos+=n;
    }
    template<class T> void pod(T& v) { static_assert(std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>); raw(&v,sizeof(v)); }
    template<class... Ts> void fields(Ts&... v) { (pod(v),...); }
    template<class T> void vec(std::vector<T>& v, std::size_t max=4u<<20) {
        std::uint64_t n=v.size(); pod(n); if(n>max || n>limit/sizeof(T)) throw std::runtime_error("invalid vector size");
        if(reading) v.resize(static_cast<std::size_t>(n)); raw(v.data(),v.size()*sizeof(T));
    }
    void finish() const { if(reading && pos!=data.size()) throw std::runtime_error("extra state data"); }
};
inline std::uint64_t state_hash(const void* ptr,std::size_t n) {
    auto* p=static_cast<const std::uint8_t*>(ptr); std::uint64_t h=14695981039346656037ull;
    for(std::size_t i=0;i<n;++i) h=(h^p[i])*1099511628211ull;
    return h;
}
}
