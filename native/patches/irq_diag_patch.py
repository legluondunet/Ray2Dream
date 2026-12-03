#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
import sys
root=Path(sys.argv[1])
def edit(path,a,b):
 p=root/path;s=p.read_text()
 if b in s:return
 if s.count(a)!=1:raise RuntimeError(f'{path}: unexpected anchor')
 p.write_text(s.replace(a,b))
edit('runtime/src/mem/dc_memory.cpp', '        t.mmio->write(t.mmio_addr, static_cast<std::uint32_t>(v), sizeof(T));', '''        // Optional trace: watch IRQ mask changes and PowerVR soft reset writes as well as RAM.
        static const bool trace_mmio=std::getenv("RAY2DREAM_TRACE_MMIO")!=nullptr;
        if(trace_mmio && on_watch_write &&
           ((t.mmio_addr>=0x005f6910u && t.mmio_addr<=0x005f6938u) || t.mmio_addr==0x005f8008u))
            on_watch_write(a,static_cast<std::uint32_t>(v),sizeof(T));
        t.mmio->write(t.mmio_addr, static_cast<std::uint32_t>(v), sizeof(T));''')
p=root/'runtime/boot/boot_main.cpp';s=p.read_text();a='''        sys.memory.on_watch_write = [&](std::uint32_t a, std::uint32_t v, unsigned size) {
            std::fprintf(''';b='''        sys.memory.on_watch_write = [&](std::uint32_t a, std::uint32_t v, unsigned size) {
            const auto phys=a&0x1fffffffu;
            if(phys>=0x005f6910u && phys<=0x005f6938u) {
                static std::array<std::uint32_t,11> last{};
                static std::array<bool,11> seen{};
                const auto idx=(phys-0x005f6910u)/4;
                if(seen[idx]&&last[idx]==v)return;
                seen[idx]=true;last[idx]=v;
            }
            if(phys==0x005f8008u || (phys>=0x005f6910u&&phys<=0x005f6938u)) {
                std::fprintf(stderr,"mmio: %08x=%08x PC=%08x PR=%08x SR=%08x frame=%llu\\n",a,v,sys.ctx.pc,sys.ctx.pr,dream::sh4::read_sr(sys.ctx),static_cast<unsigned long long>(sys.spg.frames()));
                return;
            }
            std::fprintf('''
edit('runtime/boot/boot_main.cpp',a,b)
