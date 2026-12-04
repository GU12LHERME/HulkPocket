#pragma once
#ifdef __ANDROID__
#include "vulkan_core.h"
#include "wsi_selection.h"
#include "presentation_composer.h"
#include <android/native_window.h>
#include <vulkan/vulkan_android.h>
namespace hulkpocket::vkexp {
// Experimental window-only transfer path. Guest framebuffer coherency is
// unchanged. All WSI calls occur on the D3D owner thread and the same queue.
// The separate command buffer is retired by its fence before reuse. Present
// semaphores are indexed by acquired image, not by frame-in-flight.
class AndroidSwapchain {
    VulkanDeviceContext& c_;
    ANativeWindow* window_=nullptr;
    uint64_t generation_=UINT64_MAX;
    bool disabled_=false,recreate_=false,inflight_=false;
    const char* rebuild_reason_="initial";
    VkCompositeAlphaFlagBitsKHR alpha_{};
    VkImageUsageFlags usage_{};
    WsiRecoveryBudget recovery_{};
    uint64_t next_caps_probe_=0;
    bool suboptimal_seen_=false;
    uint64_t suboptimal_acquire_=0,suboptimal_present_=0,caps_probes_=0,caps_changes_=0;
    uint64_t out_of_date_=0,surface_lost_=0,recovery_exhausted_=0,generation_changes_=0;
    VkSurfaceKHR surface_{};
    VkSwapchainKHR swapchain_{};
    VkExtent2D extent_{};
    VkFormat format_=VK_FORMAT_UNDEFINED;
    VkCommandPool pool_{};
    VkCommandBuffer cmd_{};
    VkFence fence_{};
    VkSemaphore acquired_{};
    std::vector<VkImage> images_;
    std::vector<VkSemaphore> rendered_;
    bool composition_=false;
    VkSurfaceTransformFlagBitsKHR transform_=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    std::unique_ptr<PresentationComposer> composer_;
    void Reset() noexcept {
        if(swapchain_||pool_||acquired_)vkDeviceWaitIdle(c_.dev);
        composer_.reset();
        for(auto s:rendered_)if(s)vkDestroySemaphore(c_.dev,s,nullptr);
        rendered_.clear();images_.clear();
        if(acquired_)vkDestroySemaphore(c_.dev,acquired_,nullptr);
        if(fence_)vkDestroyFence(c_.dev,fence_,nullptr);
        if(pool_)vkDestroyCommandPool(c_.dev,pool_,nullptr);
        if(swapchain_)vkDestroySwapchainKHR(c_.dev,swapchain_,nullptr);
        if(surface_)vkDestroySurfaceKHR(c_.instance,surface_,nullptr);
        if(window_)ANativeWindow_release(window_);
        acquired_={};fence_={};pool_={};cmd_={};swapchain_={};surface_={};window_=nullptr;
        inflight_=false;recreate_=false;suboptimal_seen_=false;next_caps_probe_=0;
    }
    bool Build(ANativeWindow* window,VulkanCore& core){
        ANativeWindow_acquire(window);window_=window;
        VkAndroidSurfaceCreateInfoKHR ai{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};ai.window=window;
        Check(vkCreateAndroidSurfaceKHR(c_.instance,&ai,nullptr,&surface_),"Android surface");
        VkBool32 supported=VK_FALSE;Check(vkGetPhysicalDeviceSurfaceSupportKHR(c_.physical,c_.family,surface_,&supported),"present queue support");
        std::fprintf(stderr,"HULK SWAPCHAIN queue_family=%u present_support=%u\n",c_.family,unsigned(supported));
        if(!supported)throw std::runtime_error("Graphics queue cannot present");
        VkSurfaceCapabilitiesKHR caps{};
        Check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(c_.physical,surface_,&caps),"surface caps");
        std::fprintf(stderr,"HULK SWAPCHAIN caps usage=0x%x alpha=0x%x transforms=0x%x current=0x%x extent=%ux%u min_extent=%ux%u max_extent=%ux%u min_images=%u max_images=%u\n",
            unsigned(caps.supportedUsageFlags),unsigned(caps.supportedCompositeAlpha),unsigned(caps.supportedTransforms),unsigned(caps.currentTransform),
            caps.currentExtent.width,caps.currentExtent.height,caps.minImageExtent.width,caps.minImageExtent.height,
            caps.maxImageExtent.width,caps.maxImageExtent.height,caps.minImageCount,caps.maxImageCount);
        const auto alpha=ChooseCompositeAlpha(caps.supportedCompositeAlpha);
        const auto transform=ChooseSurfaceTransform(caps);
        if(!alpha)throw std::runtime_error("No supported composite alpha");
        if(!KnownRotation(transform))throw std::runtime_error("Unsupported mirror/inherited surface transform");
        transform_=transform;
        uint32_t modes_count=0;
        Check(vkGetPhysicalDeviceSurfacePresentModesKHR(c_.physical,surface_,&modes_count,nullptr),"present mode count");
        std::vector<VkPresentModeKHR> modes(modes_count);
        Check(vkGetPhysicalDeviceSurfacePresentModesKHR(c_.physical,surface_,&modes_count,modes.data()),"present modes");
        for(auto mode:modes)std::fprintf(stderr,"HULK SWAPCHAIN present_mode=%d\n",int(mode));
        if(std::find(modes.begin(),modes.end(),VK_PRESENT_MODE_FIFO_KHR)==modes.end())throw std::runtime_error("FIFO present unavailable");
        extent_=ChooseSurfaceExtent(caps,transform_,ANativeWindow_getWidth(window),ANativeWindow_getHeight(window));
        if(!extent_.width||!extent_.height)return false;
        if(extent_.width<caps.minImageExtent.width||extent_.height<caps.minImageExtent.height||extent_.width>caps.maxImageExtent.width||extent_.height>caps.maxImageExtent.height)throw std::runtime_error("Pre-rotated extent outside advertised bounds");
        uint32_t count=0;Check(vkGetPhysicalDeviceSurfaceFormatsKHR(c_.physical,surface_,&count,nullptr),"surface format count");
        std::vector<VkSurfaceFormatKHR> formats(count);
        Check(vkGetPhysicalDeviceSurfaceFormatsKHR(c_.physical,surface_,&count,formats.data()),"surface formats");
        VkSurfaceFormatKHR chosen{},compose_format{};
        for(auto candidate:formats){
            VkFormatProperties advertised{};
            if(candidate.format!=VK_FORMAT_UNDEFINED)vkGetPhysicalDeviceFormatProperties(c_.physical,candidate.format,&advertised);
            std::fprintf(stderr,"HULK SWAPCHAIN format=%d colorspace=%d features=0x%x\n",int(candidate.format),int(candidate.colorSpace),unsigned(advertised.optimalTilingFeatures));
            if(candidate.colorSpace!=VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)continue;
            if(candidate.format==VK_FORMAT_UNDEFINED)candidate.format=Format;
            if(candidate.format!=Format&&candidate.format!=VK_FORMAT_B8G8R8A8_UNORM)continue;
            VkFormatProperties fp{};vkGetPhysicalDeviceFormatProperties(c_.physical,candidate.format,&fp);
            if((fp.optimalTilingFeatures&VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)&&(compose_format.format==VK_FORMAT_UNDEFINED||candidate.format==Format))compose_format=candidate;
            if(!(fp.optimalTilingFeatures&VK_FORMAT_FEATURE_BLIT_DST_BIT)&&!(candidate.format==Format&&extent_.width==core.W&&extent_.height==core.H))continue;
            if(chosen.format==VK_FORMAT_UNDEFINED||candidate.format==Format)chosen=candidate;
        }
        VkFormatProperties source{};vkGetPhysicalDeviceFormatProperties(c_.physical,Format,&source);
        std::fprintf(stderr,"HULK SWAPCHAIN source_features=0x%x selected_alpha=0x%x selected_transform=0x%x\n",unsigned(source.optimalTilingFeatures),unsigned(alpha),unsigned(transform));
        const bool exact=chosen.format==Format&&extent_.width==core.W&&extent_.height==core.H;
        const bool blit=bool(source.optimalTilingFeatures&VK_FORMAT_FEATURE_BLIT_SRC_BIT)&&bool(source.optimalTilingFeatures&VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT);
        composition_=RequiresComposition(caps.supportedUsageFlags,alpha,transform)||chosen.format==VK_FORMAT_UNDEFINED||(!exact&&!blit);
        if(composition_){
            if(!(caps.supportedUsageFlags&VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))throw std::runtime_error("COLOR_ATTACHMENT unavailable for required composition");
            if(!core.presentation_sampled||!(source.optimalTilingFeatures&VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)||compose_format.format==VK_FORMAT_UNDEFINED)
                throw std::runtime_error("No compatible sampled UNORM composition format");
            chosen=compose_format;
        }
        format_=chosen.format;
        uint32_t image_count=caps.minImageCount+1;
        if(caps.maxImageCount)image_count=std::min(image_count,caps.maxImageCount);
        VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        ci.surface=surface_;ci.minImageCount=image_count;ci.imageFormat=format_;ci.imageColorSpace=chosen.colorSpace;
        ci.imageExtent=extent_;ci.imageArrayLayers=1;ci.imageUsage=composition_?VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT:VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ci.imageSharingMode=VK_SHARING_MODE_EXCLUSIVE;ci.preTransform=transform;
        ci.compositeAlpha=alpha;ci.presentMode=VK_PRESENT_MODE_FIFO_KHR;ci.clipped=VK_TRUE;
        alpha_=alpha;usage_=ci.imageUsage;
        Check(vkCreateSwapchainKHR(c_.dev,&ci,nullptr,&swapchain_),"swapchain");
        count=0;Check(vkGetSwapchainImagesKHR(c_.dev,swapchain_,&count,nullptr),"swapchain image count");
        if(!count||count>32)throw std::runtime_error("Unexpected swapchain image count");
        images_.resize(count);Check(vkGetSwapchainImagesKHR(c_.dev,swapchain_,&count,images_.data()),"swapchain images");
        images_.resize(count);rendered_.resize(count);
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        Check(vkCreateSemaphore(c_.dev,&si,nullptr,&acquired_),"acquire semaphore");
        for(auto& s:rendered_)Check(vkCreateSemaphore(c_.dev,&si,nullptr,&s),"present semaphore");
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};Check(vkCreateFence(c_.dev,&fi,nullptr,&fence_),"present fence");
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};pi.queueFamilyIndex=c_.family;pi.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        Check(vkCreateCommandPool(c_.dev,&pi,nullptr,&pool_),"present pool");
        VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};ca.commandPool=pool_;ca.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;ca.commandBufferCount=1;
        Check(vkAllocateCommandBuffers(c_.dev,&ca,&cmd_),"present command buffer");
        if(composition_){composer_=std::make_unique<PresentationComposer>(c_,extent_,format_,transform_,images_);composer_->Init(core);}
        ++rebuilds;next_caps_probe_=frames+120;
        std::fprintf(stderr,"HULK SWAPCHAIN ready width=%u height=%u images=%u format=%d composition=%u reason=%s generation=%llu\n",extent_.width,extent_.height,count,int(format_),unsigned(composition_),rebuild_reason_,(unsigned long long)generation_);
        return true;
    }
    void Recover(VkResult result,const char* reason){
        if(result==VK_ERROR_OUT_OF_DATE_KHR)++out_of_date_;else ++surface_lost_;
        rebuild_reason_=reason;recreate_=true;++unavailable;
    }
    void ProbeSurface(ANativeWindow* window){
        ++caps_probes_;
        VkSurfaceCapabilitiesKHR caps{};
        const auto result=vkGetPhysicalDeviceSurfaceCapabilitiesKHR(c_.physical,surface_,&caps);
        if(result==VK_ERROR_OUT_OF_DATE_KHR||result==VK_ERROR_SURFACE_LOST_KHR){Recover(result,"capabilities-lost");return;}
        Check(result,"surface capability recheck");
        if(SurfaceConfigurationChanged(caps,transform_,extent_,alpha_,usage_,ANativeWindow_getWidth(window),ANativeWindow_getHeight(window))){
            ++caps_changes_;rebuild_reason_="capabilities-changed";recreate_=true;
        }
        next_caps_probe_=frames+(suboptimal_seen_?60:120);
    }
    void NoteSuboptimal(bool acquire){
        if(acquire)++suboptimal_acquire_;else ++suboptimal_present_;
        // First occurrence triggers a check next frame, persistent unchanged
        // SUBOPTIMAL is allowed by WSI and rechecked at a bounded cadence.
        if(!suboptimal_seen_){suboptimal_seen_=true;next_caps_probe_=frames;}
    }
    void Barrier(VkImage image,VkImageLayout old,VkImageLayout next,VkAccessFlags src,VkAccessFlags dst,VkPipelineStageFlags before,VkPipelineStageFlags after){
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};b.image=image;b.oldLayout=old;b.newLayout=next;
        b.srcAccessMask=src;b.dstAccessMask=dst;b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        vkCmdPipelineBarrier(cmd_,before,after,0,0,nullptr,0,nullptr,1,&b);
    }
public:
    uint64_t composed=0;
    uint64_t frames=0,submits=0,rebuilds=0,fallbacks=0,unavailable=0,acquire_us=0,present_us=0,wait_us=0;
    explicit AndroidSwapchain(VulkanDeviceContext& c):c_(c){}
    ~AndroidSwapchain(){Reset();}
    AndroidSwapchain(const AndroidSwapchain&)=delete;
    bool Present(ANativeWindow* window,uint64_t generation,VulkanCore& source){
        if(generation!=generation_||(window_&&window&&window_!=window)){
            Reset();generation_=generation;disabled_=false;recovery_={};
            ++generation_changes_;rebuild_reason_="window-generation";
        }
        if(!window){Reset();++unavailable;return true;}
        if(disabled_)return false;
        try{
            if(swapchain_&&!recreate_&&frames>=next_caps_probe_)ProbeSurface(window);
            if(recreate_){
                if(!recovery_.TryRebuild()){++recovery_exhausted_;throw std::runtime_error("WSI recovery budget exhausted");}
                Reset();
            }
            if(!swapchain_&&!Build(window,source)){Reset();++unavailable;return true;}
            source.FlushBatch();
            if(!source.frame_valid||!source.readback_valid)throw std::runtime_error("Presentation source not settled");
            if(inflight_){
                VulkanCore::ScopedUs timing{wait_us};
                Check(vkWaitForFences(c_.dev,1,&fence_,VK_TRUE,UINT64_MAX),"present fence wait");
                inflight_=false;
            }
            uint32_t index=0;VkResult result;
            {VulkanCore::ScopedUs timing{acquire_us};result=vkAcquireNextImageKHR(c_.dev,swapchain_,16000000,acquired_,VK_NULL_HANDLE,&index);}
            if(result==VK_TIMEOUT||result==VK_NOT_READY){++unavailable;return true;}
            if(result==VK_ERROR_OUT_OF_DATE_KHR||result==VK_ERROR_SURFACE_LOST_KHR){Recover(result,"acquire-lost");return true;}
            if(result==VK_SUBOPTIMAL_KHR)NoteSuboptimal(true);else Check(result,"acquire image");
            Check(vkResetFences(c_.dev,1,&fence_),"reset present fence");
            Check(vkResetCommandBuffer(cmd_,0),"reset present command buffer");
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            Check(vkBeginCommandBuffer(cmd_,&bi),"begin present commands");
            if(composition_)composer_->Record(cmd_,source,index);
            else{
            auto dst=images_.at(index);
            // The whole acquired image is overwritten. Discard previous
            // contents, use acquire semaphore at TRANSFER before first access.
            Barrier(dst,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,0,VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT);
            if(format_==Format&&extent_.width==source.W&&extent_.height==source.H){
                VkImageCopy region{};region.srcSubresource=region.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
                region.extent={source.W,source.H,1};
                vkCmdCopyImage(cmd_,source.target.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,dst,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region);
            }else{
                VkImageBlit region{};region.srcSubresource=region.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
                region.srcOffsets[1]={int32_t(source.W),int32_t(source.H),1};
                region.dstOffsets[1]={int32_t(extent_.width),int32_t(extent_.height),1};
                vkCmdBlitImage(cmd_,source.target.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,dst,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region,VK_FILTER_LINEAR);
            }
            Barrier(source.target.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_ACCESS_TRANSFER_READ_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT);
            Barrier(dst,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,VK_ACCESS_TRANSFER_WRITE_BIT,0,
                    VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
            }
            Check(vkEndCommandBuffer(cmd_),"end present commands");
            const VkPipelineStageFlags wait_stage=composition_?VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT:VK_PIPELINE_STAGE_TRANSFER_BIT;
            VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};si.waitSemaphoreCount=1;si.pWaitSemaphores=&acquired_;si.pWaitDstStageMask=&wait_stage;
            si.commandBufferCount=1;si.pCommandBuffers=&cmd_;si.signalSemaphoreCount=1;si.pSignalSemaphores=&rendered_.at(index);
            Check(vkQueueSubmit(c_.queue,1,&si,fence_),"present submit");inflight_=true;++submits;
            VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};pi.waitSemaphoreCount=1;pi.pWaitSemaphores=&rendered_[index];pi.swapchainCount=1;pi.pSwapchains=&swapchain_;pi.pImageIndices=&index;
            {VulkanCore::ScopedUs timing{present_us};result=vkQueuePresentKHR(c_.queue,&pi);}
            if(result==VK_ERROR_OUT_OF_DATE_KHR||result==VK_ERROR_SURFACE_LOST_KHR){Recover(result,"present-lost");return true;}
            if(result==VK_SUBOPTIMAL_KHR)NoteSuboptimal(false);else Check(result,"queue present");
            ++frames;recovery_.Presented();if(composition_)++composed;return true;
        }catch(const std::exception& ex){
            Reset();disabled_=true;++fallbacks;
            std::fprintf(stderr,"HULK SWAPCHAIN fallback reason=%s\n",ex.what());return false;
        }
    }
    std::string Counters()const{
        return " vk_present_composed="+std::to_string(composed)+" vk_present_frames="+std::to_string(frames)+" vk_present_submits="+std::to_string(submits)+
            " vk_present_rebuilds="+std::to_string(rebuilds)+" vk_present_fallbacks="+std::to_string(fallbacks)+
            " vk_present_suboptimal_acquire="+std::to_string(suboptimal_acquire_)+" vk_present_suboptimal_present="+std::to_string(suboptimal_present_)+
            " vk_present_caps_probes="+std::to_string(caps_probes_)+" vk_present_caps_changes="+std::to_string(caps_changes_)+
            " vk_present_out_of_date="+std::to_string(out_of_date_)+" vk_present_surface_lost="+std::to_string(surface_lost_)+
            " vk_present_recovery_exhausted="+std::to_string(recovery_exhausted_)+" vk_present_generation_changes="+std::to_string(generation_changes_)+
            " vk_present_unavailable="+std::to_string(unavailable)+" vk_present_acquire_us="+std::to_string(acquire_us)+
            " vk_present_queue_us="+std::to_string(present_us)+" vk_present_wait_us="+std::to_string(wait_us);
    }
};
}
#endif
