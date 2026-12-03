#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
import sys
root=Path(sys.argv[1])
def edit(path, changes):
    p=root/path
    s=p.read_text()
    for a,b in changes:
        if b in s: continue
        if s.count(a)!=1: raise RuntimeError(f'{path}: unexpected source: {a[:100]}')
        s=s.replace(a,b)
    p.write_text(s)
edit('render/src/texture.cpp', [
('std::uint32_t TextureInfo::size_bytes() const noexcept {', '''// The mip chain reserves three texels before the 1x1 level; VQ reserves a
// single index for 1x1 and 2x2 together. See Flycast TexCache.cpp mip tables.
static u32 mipmap_base_offset(const TextureInfo& info) {
    if (!info.mipmapped) return 0;
    u32 texels=3;
    for(u32 n=1;n<info.width;n<<=1) texels+=n*n;
    if(info.vq) return texels/4;
    if(info.format==PixelFormat::Palette4) return texels/2;
    if(info.format==PixelFormat::Palette8) return texels;
    return texels*2;
}
std::uint32_t TextureInfo::size_bytes() const noexcept {'''),
('''    u32 texels = width * height;
    // A mipmapped texture is followed by its whole chain, each level a quarter of the last, which
    // converges on a third more texels. Rounded up: this bounds an invalidation range, and
    // guessing low there means a stale texture, which is the worse way to be wrong.
    if (mipmapped)
        texels += texels / 3u + 1u;''','''    const u32 texels = width * height;
    const u32 prefix = mipmap_base_offset(*this);'''),
('return 256u * 8u + texels / 4u;', 'return prefix + 256u * 8u + texels / 4u;'),
('return texels / 2u;', 'return prefix + texels / 2u;'),
('return texels;\n        case PixelFormat::Argb1555:', 'return prefix + texels;\n        case PixelFormat::Argb1555:'),
('return texels * 2u;', 'return prefix + texels * 2u;'),
('''u32 mipmap_base_offset(const TextureInfo& info) {
    if (!info.mipmapped)
        return 0;
    u32 offset = 0;
    for (u32 size = 1; size < info.width; size <<= 1) {
        u32 texels = size * size;
        if (info.vq)
            texels /= 4;  // one index byte per 2x2 block
        else if (info.format == PixelFormat::Palette4)
            texels /= 2;
        else if (info.format != PixelFormat::Palette8)
            texels *= 2;
        offset += texels;
    }
    // The chain begins after a single texel's worth of padding.
    return offset + (info.vq ? 1u : (info.format == PixelFormat::Palette8 ? 1u : 2u));
}''','// Mipmap offset is shared with size_bytes above.')])
edit('render/include/dream/render/texture.h', [('    std::string describe() const;', '''    std::string describe() const;
    // Exact VRAM snapshot for cache freshness; empty means invalid range.
    std::vector<std::uint8_t> snapshot(const std::uint8_t* vram, std::size_t size) const;
    bool matches_snapshot(const std::vector<std::uint8_t>& saved, const std::uint8_t* vram, std::size_t size) const;''')])
edit('render/src/texture.cpp', [('std::string TextureInfo::describe() const {','''std::vector<std::uint8_t> TextureInfo::snapshot(const std::uint8_t* vram, std::size_t size) const {
    const auto n=size_bytes();
    if(!vram || !n || address>size || n>size-address) return {};
    return {vram+address,vram+address+n};
}
bool TextureInfo::matches_snapshot(const std::vector<std::uint8_t>& saved,const std::uint8_t* vram,std::size_t size) const {
    const auto n=size_bytes();
    return vram && n && saved.size()==n && address<=size && n<=size-address &&
        std::memcmp(saved.data(),vram+address,n)==0;
}
std::string TextureInfo::describe() const {''')])
edit('render/include/dream/render/vk/texture_cache.h', [('std::uint32_t decoded = 0, failed = 0, hits = 0;', 'std::uint32_t decoded = 0, failed = 0, hits = 0, refreshed = 0;'),('        TextureInfo info;', '        TextureInfo info;\n        std::vector<std::uint8_t> source;')])
edit('render/src/vk/texture_cache.cpp', [('''(static_cast<std::uint64_t>(tcw) << 32) | (tsp & 0x3Fu) | (tiled ? 0x40u : 0u);''','''(static_cast<std::uint64_t>(tcw) << 32) | (tsp & 0x7E03Fu) | (tiled ? 0x40u : 0u);'''),('''        ++hits;
        return it->second.set;''','''        // The guest can overwrite texture bytes without changing TCW/TSP. Previous
        // offscreen renders are fenced; this entry is not yet used by this frame.
        if (!it->second.set || it->second.info.matches_snapshot(it->second.source, vram_, vram_size_)) {
            ++hits;
            return it->second.set;
        }
        vkDeviceWaitIdle(ctx_->device());
        free_entry(it->second);
        entries_.erase(it);
        ++refreshed;'''),('    ++decoded;\n    VkDescriptorSet set = e.set;', '    e.source = e.info.snapshot(vram_, vram_size_);\n    ++decoded;\n    VkDescriptorSet set = e.set;')])
edit('render/src/vk/renderer.cpp', [('(p.tsp & 0x3Fu);','(p.tsp & 0x7E03Fu);')])
edit('runtime/boot/boot_main.cpp', [('        if (live->have_frame)\n            std::printf("window: last shown', '        std::printf("Ray2Dream texture cache: %u guest VRAM refreshes, %u hits\\n", live->renderer.textures().refreshed, live->renderer.textures().hits);\n        if (live->have_frame)\n            std::printf("window: last shown')])
