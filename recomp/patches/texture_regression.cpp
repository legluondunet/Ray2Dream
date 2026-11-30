#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"
#include "dream/render/texture.h"
#include <array>
using namespace dream::render;
TEST_CASE("mip level address and texture refresh") {
    for (unsigned shift=0;shift<8;++shift) {
        TextureInfo t;
        REQUIRE(describe_texture((1u<<27)|(1u<<31), (shift<<3)|shift,0,t));
        const unsigned n=8u<<shift;
        const unsigned prefix=2*((n*n-1)/3+3);
        CHECK(t.size_bytes()==prefix+n*n*2);
        std::vector<uint8_t> v(t.size_bytes()+1,0);
        v[prefix]=0;v[prefix+1]=0xf8;
        std::vector<uint32_t> out; uint32_t pal[1024]{};
        REQUIRE(decode_texture(t,v.data(),v.size(),pal,out));
        CHECK(out[0]==0xff0000ffu);
        auto snapshot=t.snapshot(v.data(),v.size());
        CHECK(t.matches_snapshot(snapshot,v.data(),v.size()));
        v.back()=1;
        CHECK(t.matches_snapshot(snapshot,v.data(),v.size()));
        v[t.size_bytes()-1]=1;
        CHECK_FALSE(t.matches_snapshot(snapshot,v.data(),v.size()));
        CHECK_FALSE(t.matches_snapshot(snapshot,v.data(),t.size_bytes()-1));
        CHECK(t.snapshot(v.data(),t.size_bytes()-1).empty());
    }
}
TEST_CASE("VQ and palette mip source range") {
    TextureInfo t;
    REQUIRE(describe_texture((1u<<27)|(1u<<30)|(1u<<31),9,0,t));
    CHECK(t.size_bytes()==2048+0x16+64);
    REQUIRE(describe_texture((6u<<27)|(1u<<31),9,0,t));
    CHECK(t.size_bytes()==0x58+256);
    REQUIRE(describe_texture((5u<<27)|(1u<<31),9,0,t));
    CHECK(t.size_bytes()==0x58/2+128);
}
