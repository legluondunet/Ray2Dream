// SPDX-License-Identifier: GPL-2.0-only
#include "direct_boot.hpp"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
namespace fs = std::filesystem;
int main(int argc, char** argv) {
    if (argc != 3) { std::fprintf(stderr, "Usage: Ray2DreamExtractBoot original.chd output-BOOT.BIN\n"); return 2; }
    try {
        const fs::path path = fs::absolute(argv[1]);
        auto ext = path.extension().string();
        for (auto& c: ext) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        if (ext != ".chd" || !fs::is_regular_file(path)) throw std::runtime_error("Original CHD file required");
        std::string err;
        auto disc = dream::gdrom::open_disc(path, err);
        if (!disc) throw std::runtime_error(err);
        const auto original = ray2dream::read_original(*disc);
        const fs::path out = argv[2];
        if (fs::exists(out)) throw std::runtime_error("Output exists; refusing to overwrite");
        std::ofstream f(out, std::ios::binary | std::ios::out);
        f.write(original.boot.data(), static_cast<std::streamsize>(original.boot.size()));
        f.close();
        if (!f) { fs::remove(out); throw std::runtime_error("Could not write verified boot file"); }
        std::printf("%s\n", original.region.c_str());
        return 0;
    } catch (const std::exception& e) { std::fprintf(stderr, "Ray2DreamExtractBoot: %s\n", e.what()); return 2; }
}
