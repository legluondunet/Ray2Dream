#include "dream/render/vk/context.h"
#include "dream/render/vk/resources.h"
#include <cstdio>
#include <cstdint>
using namespace dream::render::vk;
int main(){
    Context ctx;if(!ctx.create({},false)){std::fprintf(stderr,"%s\n",ctx.error().c_str());return 2;}
    std::printf("Device: %s\n",ctx.caps().device_name.c_str());
    HostBuffer counts,fragments,flag;
    const auto usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    constexpr VkDeviceSize count_size=(1280ull*960+1)*4;
    if(!counts.ensure(ctx,count_size,usage,true)||!fragments.ensure(ctx,1280ull*960*256,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,true)||!flag.ensure(ctx,4,VK_BUFFER_USAGE_TRANSFER_DST_BIT))return 3;
    if(counts.mapped()||fragments.mapped()||!flag.mapped())return 4;
    VkCommandPoolCreateInfo pi{};pi.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;pi.queueFamilyIndex=ctx.queue_family();pi.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    VkCommandPool pool{};if(vkCreateCommandPool(ctx.device(),&pi,nullptr,&pool)!=VK_SUCCESS)return 5;
    VkCommandBufferAllocateInfo ai{};ai.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;ai.commandPool=pool;ai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;ai.commandBufferCount=1;
    VkCommandBuffer cmd{};if(vkAllocateCommandBuffers(ctx.device(),&ai,&cmd)!=VK_SUCCESS)return 6;
    unsigned checks=0;
    for(unsigned i=0;i<8;i++){
        vkResetCommandBuffer(cmd,0);VkCommandBufferBeginInfo bi{};bi.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;if(vkBeginCommandBuffer(cmd,&bi)!=VK_SUCCESS)return 7;
        VkBufferMemoryBarrier b{};b.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.buffer=counts.handle();b.size=VK_WHOLE_SIZE;
        b.srcAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT;b.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,1,&b,0,nullptr);
        vkCmdFillBuffer(cmd,counts.handle(),0,VK_WHOLE_SIZE,0);
        if(i%2){ // Simulate an overflow marker, via transfer rather than an OIT shader.
            b.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;b.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,1,&b,0,nullptr);
            vkCmdFillBuffer(cmd,counts.handle(),0,4,1);
        }
        b.size=4;b.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;b.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,1,&b,0,nullptr);
        const VkBufferCopy copy{0,0,4};vkCmdCopyBuffer(cmd,counts.handle(),flag.handle(),1,&copy);
        b.buffer=flag.handle();b.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;b.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,nullptr,1,&b,0,nullptr);
        if(vkEndCommandBuffer(cmd)!=VK_SUCCESS)return 8;
        VkSubmitInfo si{};si.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO;si.commandBufferCount=1;si.pCommandBuffers=&cmd;
        if(vkQueueSubmit(ctx.queue(),1,&si,VK_NULL_HANDLE)!=VK_SUCCESS||vkQueueWaitIdle(ctx.queue())!=VK_SUCCESS)return 9;
        auto value=*static_cast<const std::uint32_t*>(flag.mapped());std::printf("Cycle %u expected=%u actual=%u\n",i,i%2,value);if(value!=i%2)return 10;++checks;
    }
    vkDestroyCommandPool(ctx.device(),pool,nullptr);std::printf("%u/%u transfer checks passed; no OIT shader execution\n",checks,8u);
}
