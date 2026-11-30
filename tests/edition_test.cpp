// SPDX-License-Identifier: GPL-2.0-only
#include "../src/editions.hpp"
using namespace ray2dream;
int main() {
    for (const auto& e: editions) {
        if (identify(e.product,e.revision,e.boot_sha256,e.ip_sha256,e.boot_size)!=&e) return 1;
        if (identify(e.product,e.revision,e.boot_sha256,e.ip_sha256,e.boot_size+1)) return 2;
        if (identify(e.product,e.revision,"invalid",e.ip_sha256,e.boot_size)) return 3;
        if (identify(e.product,e.revision,e.boot_sha256,"invalid",e.boot_size)) return 4;
        if (identify("unknown",e.revision,e.boot_sha256,e.ip_sha256,e.boot_size)) return 5;
    }
    return 0;
}
