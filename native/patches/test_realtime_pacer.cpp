#include "realtime_pacer.hpp"
#include <cassert>
#include <chrono>
#include <functional>
#include <iostream>
using namespace std::chrono_literals;
using P=ray2dream::RealtimePacer;
int main() {
    const P::Time start{};
    P p(start);
    assert(p.delay(start+10ms, 4000000)==10ms);
    assert(p.delay(start+25ms, 4000000)==0ms);
    assert(p.rebases()==0);
    assert(p.delay(start+2s, 4000000)==0ms);
    assert(p.rebases()==1);
    assert(p.rebased()==1980ms);
    assert(p.delay(start+2010ms, 8000000)==10ms);
    p.pause(5s);
    assert(p.delay(start+7010ms, 8000000)==10ms);
    assert(p.rebases()==1);
    // The returned callback must own its pacing state after the creating scope ends.
    auto make=[&](){ P local(start); return [local](P::Time t, std::uint64_t c) mutable {return local.delay(t,c);};};
    auto callback=make();
    assert(callback(start+10s,4000000)==0ms);
    assert(callback(start+10010ms,8000000)==10ms);
    std::cout << "11 pacing assertions passed\n";
}
