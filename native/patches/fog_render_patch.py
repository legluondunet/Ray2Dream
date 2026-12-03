#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
import sys
root=Path(sys.argv[1])
def edit(path,changes):
 p=root/path;s=p.read_text()
 for a,b in changes:
  if b in s:continue
  if s.count(a)!=1:raise RuntimeError(f'{path}: unexpected anchor {a[:80]}')
  s=s.replace(a,b)
 p.write_text(s)
edit('render/include/dream/render/vk/renderer.h',[
 ('#include "dream/render/display_list.h"','#include "dream/render/display_list.h"\n#include "dream/render/fog.h"'),
 ('    float alpha_ref = 1.0f / 255.0f;','    float alpha_ref = 1.0f / 255.0f;\n    FogSettings fog{};\n    bool fog_enabled = false;'),
 ('    HostBuffer vertices_;','    HostBuffer vertices_;\n    HostBuffer fog_buffer_;\n    VkDescriptorSetLayout fog_layout_ = VK_NULL_HANDLE;\n    VkDescriptorPool fog_pool_ = VK_NULL_HANDLE;\n    VkDescriptorSet fog_set_ = VK_NULL_HANDLE;')])
edit('render/src/vk/renderer.cpp',[
 ('// What identifies a texture within one frame:', '''// std140: vec4 colors and parameters, then 32 uvec4 groups of four entries.
struct alignas(16) FogUniform {
    float table_colour[4], vertex_colour[4], params[4];
    std::uint32_t entries[128];
};
static_assert(sizeof(FogUniform) == 560);
void unpack_fog_colour(std::uint32_t rgba, float* out) {
    for (unsigned i=0;i<4;++i) out[i]=static_cast<float>((rgba>>(8*i))&255u)/255.0f;
}

// What identifies a texture within one frame:'''),
 ('    VkPushConstantRange range{};', '''    binding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    if (vkCreateDescriptorSetLayout(ctx.device(), &dslci, nullptr, &fog_layout_) != VK_SUCCESS) {
        error_ = "fog descriptor layout creation failed";
        return false;
    }
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1};
    VkDescriptorPoolCreateInfo pool{};
    pool.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool.maxSets=1; pool.poolSizeCount=1; pool.pPoolSizes=&ps;
    if(vkCreateDescriptorPool(ctx.device(), &pool, nullptr, &fog_pool_) != VK_SUCCESS) {
        error_="fog descriptor pool creation failed"; return false;
    }
    VkDescriptorSetAllocateInfo alloc{};
    alloc.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    alloc.descriptorPool=fog_pool_; alloc.descriptorSetCount=1; alloc.pSetLayouts=&fog_layout_;
    if(vkAllocateDescriptorSets(ctx.device(), &alloc, &fog_set_) != VK_SUCCESS ||
       !fog_buffer_.ensure(ctx,sizeof(FogUniform),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)) {
        error_="fog uniform allocation failed"; return false;
    }
    VkDescriptorBufferInfo bi{fog_buffer_.handle(),0,sizeof(FogUniform)};
    VkWriteDescriptorSet wr{};
    wr.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; wr.dstSet=fog_set_;
    wr.descriptorCount=1;wr.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;wr.pBufferInfo=&bi;
    vkUpdateDescriptorSets(ctx.device(),1,&wr,0,nullptr);
    VkPushConstantRange range{};'''),
 ('    plci.setLayoutCount = 1;\n    plci.pSetLayouts = &set_layout_;','    const VkDescriptorSetLayout layouts[] = {set_layout_,fog_layout_};\n    plci.setLayoutCount = 2;\n    plci.pSetLayouts = layouts;'),
 ('    const VkDeviceSize zero = 0;', '''    FogUniform fog{};
    unpack_fog_colour(geometry.fog.table_colour,fog.table_colour);
    unpack_fog_colour(geometry.fog.vertex_colour,fog.vertex_colour);
    fog.params[0]=geometry.fog.density;
    fog.params[1]=geometry.fog_enabled?1.0f:0.0f;
    for(unsigned i=0;i<128;++i)
        fog.entries[i]=(std::uint32_t(geometry.fog.factor[i])<<8)|geometry.fog.delta[i];
    fog_buffer_.write(&fog,sizeof(fog));
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout_,1,1,&fog_set_,0,nullptr);
    const VkDeviceSize zero = 0;'''),
 ('        if (item.blended)\n            ++blended_polygons;', '        push.mode |= static_cast<std::int32_t>(tsp_fog_control(p.tsp)) << 7;\n        if (item.blended)\n            ++blended_polygons;'),
 ('    vertices_.destroy();','    vertices_.destroy();\n    if(fog_pool_) vkDestroyDescriptorPool(ctx_->device(),fog_pool_,nullptr);\n    if(fog_layout_) vkDestroyDescriptorSetLayout(ctx_->device(),fog_layout_,nullptr);\n    fog_pool_=VK_NULL_HANDLE; fog_layout_=VK_NULL_HANDLE; fog_set_=VK_NULL_HANDLE;\n    fog_buffer_.destroy();')])
edit('render/shaders/geometry.frag',[
 ('layout(set = 0, binding = 0) uniform sampler2D tex;', '''layout(set = 0, binding = 0) uniform sampler2D tex;
layout(std140,set=1,binding=0) uniform Fog {
    vec4 table_colour;
    vec4 vertex_colour;
    vec4 params;
    uvec4 entries[32];
} fog;
float fog_coefficient(float inv_w) {
    float z=clamp(fog.params.x*inv_w,1.0,255.9999);
    float e=floor(log2(z));
    float m=z*16.0/exp2(e)-16.0;
    uint idx=uint(clamp(floor(m)+16.0*e,0.0,127.0));
    uint word=fog.entries[idx/4u][idx%4u];
    return mix(float((word>>8)&255u),float(word&255u),fract(m))/255.0;
}'''),
 ('    vec4 colour = base;', '''    int fog_mode=(push.mode>>7)&3;
    bool fog_enabled=fog.params.y>0.5;
    if(fog_enabled && fog_mode==3)
        base=vec4(fog.table_colour.rgb,fog_coefficient(inv_w));
    vec4 colour = base;'''),
 ('    // Punch-through polygons are opaque geometry', '''    if(fog_enabled && fog_mode==0)
        colour.rgb=mix(colour.rgb,fog.table_colour.rgb,fog_coefficient(inv_w));
    if(fog_enabled && fog_mode==1 && (push.mode&16)!=0)
        colour.rgb=mix(colour.rgb,fog.vertex_colour.rgb,clamp(offset_colour.a,0.0,1.0));

    // Punch-through polygons are opaque geometry''')])
edit('runtime/boot/boot_main.cpp',[
 ('        geometry.alpha_ref = static_cast<float>(pvr_.reg(0x11C) & 0xFFu) / 255.0f;', '''        geometry.alpha_ref = static_cast<float>(pvr_.reg(0x11C) & 0xFFu) / 255.0f;
        dream::render::describe_fog(pvr_.reg_block(),geometry.fog);
        geometry.fog_enabled=std::getenv("RAY2DREAM_NO_FOG")==nullptr;''')])
edit('render/src/view_main.cpp',[
 ('            geometry.alpha_ref = static_cast<float>(pvr_regs[0x11C / 4] & 0xFFu) / 255.0f;', '''            geometry.alpha_ref = static_cast<float>(pvr_regs[0x11C / 4] & 0xFFu) / 255.0f;
            dream::render::describe_fog(pvr_regs.data(),geometry.fog);
            geometry.fog_enabled=std::getenv("RAY2DREAM_NO_FOG")==nullptr;''')])
