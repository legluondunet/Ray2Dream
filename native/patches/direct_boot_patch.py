#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
import sys
p=Path(sys.argv[1])/'runtime/boot/boot_main.cpp'
s=p.read_text(encoding='utf-8')
if 'RAY2DREAM_DIRECT_BOOT' not in s:
    def rep(a,b):
        global s
        if s.count(a)!=1: raise RuntimeError('Unexpected boot source: '+a[:80])
        s=s.replace(a,b)
    rep('#include <string_view>\nnamespace dream::sh4', '#include <string_view>\n#ifdef RAY2DREAM_DIRECT_BOOT\n#include "direct_boot.hpp"\n#endif\nnamespace dream::sh4')
    rep('    std::string config, report, sample_file, dump;', '''    std::string config, report, sample_file, dump;
#ifdef RAY2DREAM_DIRECT_BOOT
    std::string original_disc;
    bool check_disc=false, direct_headless=false;
#endif''')
    rep('        if (!std::strcmp(argv[i], "--config") && i + 1 < argc)', '''#ifdef RAY2DREAM_DIRECT_BOOT
        if (!std::strcmp(argv[i], "--disc") && i+1<argc) original_disc=argv[++i];
        else if (!std::strcmp(argv[i], "--check-disc")) check_disc=true;
        else if (!std::strcmp(argv[i], "--headless")) direct_headless=true;
        else
#endif
        if (!std::strcmp(argv[i], "--config") && i + 1 < argc)''')
    rep('            usage(argv[0], stdout);', '''#ifdef RAY2DREAM_DIRECT_BOOT
            std::puts("Ray2Dream: launch without arguments to detect a CHD beside the executable.\\n"
                      "  --disc FILE   select original CHD\\n  --check-disc   verify and identify only\\n  --headless     direct boot without Vulkan window");
#endif
            usage(argv[0], stdout);''')
    rep('    if (config.empty()) {\n        std::fprintf(stderr, "--config is required\\n");\n        return 2;\n    }', '''#ifdef RAY2DREAM_DIRECT_BOOT
    const bool direct=config.empty();
    if (!direct && (!original_disc.empty() || check_disc || direct_headless)) {
        std::fprintf(stderr,"--config cannot be combined with direct boot options\\n");return 2;
    }
    if (direct) window_mode=!direct_headless && !check_disc;
#else
    if (config.empty()) {
        std::fprintf(stderr, "--config is required\\n");
        return 2;
    }
#endif''')
    a=s.index('    dream::translator::GameConfig cfg;\n    std::string err;')
    b=s.index('\n    dream::System sys;',a)
    old=s[a:b]
    new='''    dream::translator::GameConfig cfg;
    std::string err;
    std::unique_ptr<dream::gdrom::Disc> disc;
    std::vector<char> bytes;
#ifdef RAY2DREAM_DIRECT_BOOT
    if (direct) {
        try {
            namespace fs=std::filesystem;
            const auto directory=ray2dream::executable_dir();
            auto path=original_disc.empty()?ray2dream::find_chd(directory):fs::absolute(fs::u8path(original_disc));
            auto ext=path.extension().string();for(auto& c:ext)if(c>='A'&&c<='Z')c=static_cast<char>(c-'A'+'a');
            if(ext!=".chd" || !fs::is_regular_file(path))throw std::runtime_error("Original CHD file required");
            disc=dream::gdrom::open_disc(path,err);if(!disc)throw std::runtime_error(err);
            auto original=ray2dream::read_original(*disc);
            cfg=std::move(original.config);bytes=std::move(original.boot);cfg.disc_image=path;
            std::printf("Ray2Dream original CHD: %s (%s), IP.BIN and 1ST_READ.BIN SHA256 verified\\n", original.region.c_str(),cfg.product.c_str());
            if(check_disc)return 0;
            const auto paths=ray2dream::storage_paths(directory);
            fs::create_directories(paths.config);fs::create_directories(paths.data/"saves");fs::create_directories(paths.state);
            if(vmu.empty())vmu=(paths.data/"saves"/(original.region+".vmu")).string();
            if(!bindings_file_set){bindings_file=((paths.config==directory?paths.state:paths.config)/"controller-bindings.toml").string();bindings_file_set=true;}
            if(report.empty())report=((paths.config==directory?directory:paths.state)/"Ray2Dream.log").string();
        } catch(const std::exception& e){std::fprintf(stderr,"Ray2Dream: %s\\n",e.what());return 2;}
    } else
#endif
    {
        if (!dream::translator::load_game_config(config, cfg, err)) {
            std::fprintf(stderr, "%s\\n", err.c_str());return 2;
        }
        if (cfg.disc_image) {
            disc=dream::gdrom::open_disc(*cfg.disc_image,err);
            if(!disc){std::fprintf(stderr,"disc: %s\\n",err.c_str());return 2;}
        }
        std::ifstream in(cfg.binary_path,std::ios::binary);
        if(!in){std::fprintf(stderr,"cannot read %s\\n",cfg.binary_path.string().c_str());return 2;}
        bytes.assign(std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>());
    }
#ifdef RAY2DREAM_MULTI_REGION
    if (!dream::sh4::select_ray2dream_region(cfg.product)) {
        std::fprintf(stderr, "Unsupported Ray2Dream translation product: %s\\n", cfg.product.c_str());return 2;
    }
#endif
'''
    # Keep the original refusal before opening a disc for the legacy config path.
    new=new.replace('        if (cfg.disc_image) {','''#ifdef RAY2DREAM_MULTI_REGION
        if (!dream::sh4::select_ray2dream_region(cfg.product)) {
            std::fprintf(stderr,"Unsupported Ray2Dream translation product: %s\\n",cfg.product.c_str());return 2;
        }
#endif
        if (cfg.disc_image) {''').replace('#ifdef RAY2DREAM_MULTI_REGION\n    if (!dream::sh4::select_ray2dream_region(cfg.product)) {','#ifdef RAY2DREAM_DIRECT_BOOT\n    if (direct && !dream::sh4::select_ray2dream_region(cfg.product)) {')
    s=s[:a]+new+s[b:]
    p.write_text(s,encoding='utf-8')
