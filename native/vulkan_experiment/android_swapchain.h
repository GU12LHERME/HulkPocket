#pragma once
#ifdef __ANDROID__
#include "vulkan_core.h"
#include "wsi_selection.h"
#include "presentation_shaders.h"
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
    VkRenderPass compose_pass_{};
    VkDescriptorSetLayout compose_layout_{};
    VkDescriptorPool compose_pool_{};
    VkDescriptorSet compose_set_{};
    VkPipelineLayout compose_pipeline_layout_{};
    VkPipeline compose_pipeline_{};
    VkSampler compose_sampler_{};
    VkImageView source_view_{};
    std::vector<VkImageView> views_;
    std::vector<VkFramebuffer> framebuffers_;
    void BuildComposition(VulkanCore& source){
        if(!source.presentation_sampled)throw std::runtime_error("Source image not sampleable");
        VkAttachmentDescription a{};a.format=format_;a.samples=VK_SAMPLE_COUNT_1_BIT;
        a.loadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;a.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        a.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;a.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;a.finalLayout=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        VkAttachmentReference ar{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;sub.colorAttachmentCount=1;sub.pColorAttachments=&ar;
        VkSubpassDependency dep{};dep.srcSubpass=VK_SUBPASS_EXTERNAL;dep.dstSubpass=0;
        dep.srcStageMask=dep.dstStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;dep.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};rp.attachmentCount=1;rp.pAttachments=&a;rp.subpassCount=1;rp.pSubpasses=&sub;rp.dependencyCount=1;rp.pDependencies=&dep;
        Check(vkCreateRenderPass(c_.dev,&rp,nullptr,&compose_pass_),"compose pass");
        views_.resize(images_.size());framebuffers_.resize(images_.size());
        for(size_t i=0;i<images_.size();++i){
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};vi.image=images_[i];vi.viewType=VK_IMAGE_VIEW_TYPE_2D;vi.format=format_;
            vi.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
            Check(vkCreateImageView(c_.dev,&vi,nullptr,&views_[i]),"compose view");
            VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};fb.renderPass=compose_pass_;fb.attachmentCount=1;fb.pAttachments=&views_[i];fb.width=extent_.width;fb.height=extent_.height;fb.layers=1;
            Check(vkCreateFramebuffer(c_.dev,&fb,nullptr,&framebuffers_[i]),"compose framebuffer");
        }
        VkDescriptorSetLayoutBinding bindings[]={{2,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},{6,VK_DESCRIPTOR_TYPE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr}};
        VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};dl.bindingCount=2;dl.pBindings=bindings;
        Check(vkCreateDescriptorSetLayout(c_.dev,&dl,nullptr,&compose_layout_),"compose descriptor layout");
        VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1},{VK_DESCRIPTOR_TYPE_SAMPLER,1}};
        VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};dp.maxSets=1;dp.poolSizeCount=2;dp.pPoolSizes=sizes;
        Check(vkCreateDescriptorPool(c_.dev,&dp,nullptr,&compose_pool_),"compose descriptor pool");
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};da.descriptorPool=compose_pool_;da.descriptorSetCount=1;da.pSetLayouts=&compose_layout_;
        Check(vkAllocateDescriptorSets(c_.dev,&da,&compose_set_),"compose descriptor set");
        VkSamplerCreateInfo sc{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};sc.magFilter=sc.minFilter=VK_FILTER_LINEAR;
        sc.addressModeU=sc.addressModeV=sc.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;sc.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
        Check(vkCreateSampler(c_.dev,&sc,nullptr,&compose_sampler_),"compose sampler");
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};pl.setLayoutCount=1;pl.pSetLayouts=&compose_layout_;
        Check(vkCreatePipelineLayout(c_.dev,&pl,nullptr,&compose_pipeline_layout_),"compose pipeline layout");
        VkShaderModule vs{},fs{};
        try{
            vs=source.Module(Compile(PresentVertexHlsl,EShLangVertex));fs=source.Module(Compile(PresentFragmentHlsl(transform_),EShLangFragment));
            VkPipelineShaderStageCreateInfo stages[2]{};
            stages[0].sType=stages[1].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[0].stage=VK_SHADER_STAGE_VERTEX_BIT;stages[0].module=vs;stages[0].pName="main";
            stages[1].stage=VK_SHADER_STAGE_FRAGMENT_BIT;stages[1].module=fs;stages[1].pName="main";
            VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};ia.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            VkViewport viewport{0,0,float(extent_.width),float(extent_.height),0,1};VkRect2D scissor{{0,0},extent_};
            VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};vp.viewportCount=vp.scissorCount=1;vp.pViewports=&viewport;vp.pScissors=&scissor;
            VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};rs.polygonMode=VK_POLYGON_MODE_FILL;rs.cullMode=VK_CULL_MODE_NONE;rs.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE;rs.lineWidth=1;
            VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};ms.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
            VkPipelineColorBlendAttachmentState cb{};cb.colorWriteMask=15;
            VkPipelineColorBlendStateCreateInfo bs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};bs.attachmentCount=1;bs.pAttachments=&cb;
            VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};gp.stageCount=2;gp.pStages=stages;gp.pVertexInputState=&vi;gp.pInputAssemblyState=&ia;gp.pViewportState=&vp;gp.pRasterizationState=&rs;gp.pMultisampleState=&ms;gp.pColorBlendState=&bs;gp.layout=compose_pipeline_layout_;gp.renderPass=compose_pass_;
            Check(vkCreateGraphicsPipelines(c_.dev,c_.pipeline_cache,1,&gp,nullptr,&compose_pipeline_),"compose pipeline");
        }catch(...){if(vs)vkDestroyShaderModule(c_.dev,vs,nullptr);if(fs)vkDestroyShaderModule(c_.dev,fs,nullptr);throw;}
        vkDestroyShaderModule(c_.dev,vs,nullptr);vkDestroyShaderModule(c_.dev,fs,nullptr);
    }
    void Compose(VulkanCore& source,uint32_t index){
        if(source_view_!=source.target.view){
            VkDescriptorImageInfo image{};image.imageView=source.target.view;image.imageLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            VkDescriptorImageInfo sampler{};sampler.sampler=compose_sampler_;
            VkWriteDescriptorSet wr[2]{};
            for(auto& w:wr){w.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;w.dstSet=compose_set_;w.descriptorCount=1;}
            wr[0].dstBinding=2;wr[0].descriptorType=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;wr[0].pImageInfo=&image;
            wr[1].dstBinding=6;wr[1].descriptorType=VK_DESCRIPTOR_TYPE_SAMPLER;wr[1].pImageInfo=&sampler;
            vkUpdateDescriptorSets(c_.dev,2,wr,0,nullptr);source_view_=source.target.view;
        }
        Barrier(source.target.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};bi.renderPass=compose_pass_;bi.framebuffer=framebuffers_.at(index);bi.renderArea={{0,0},extent_};
        vkCmdBeginRenderPass(cmd_,&bi,VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(cmd_,VK_PIPELINE_BIND_POINT_GRAPHICS,compose_pipeline_);
        vkCmdBindDescriptorSets(cmd_,VK_PIPELINE_BIND_POINT_GRAPHICS,compose_pipeline_layout_,0,1,&compose_set_,0,nullptr);
        vkCmdDraw(cmd_,3,1,0,0);vkCmdEndRenderPass(cmd_);
        Barrier(source.target.image,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_SHADER_READ_BIT,VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    }
    void Reset() noexcept {
        if(swapchain_||pool_||acquired_)vkDeviceWaitIdle(c_.dev);
        if(compose_pipeline_)vkDestroyPipeline(c_.dev,compose_pipeline_,nullptr);
        if(compose_pipeline_layout_)vkDestroyPipelineLayout(c_.dev,compose_pipeline_layout_,nullptr);
        if(compose_pool_)vkDestroyDescriptorPool(c_.dev,compose_pool_,nullptr);
        if(compose_layout_)vkDestroyDescriptorSetLayout(c_.dev,compose_layout_,nullptr);
        if(compose_sampler_)vkDestroySampler(c_.dev,compose_sampler_,nullptr);
        for(auto fb:framebuffers_)if(fb)vkDestroyFramebuffer(c_.dev,fb,nullptr);
        for(auto view:views_)if(view)vkDestroyImageView(c_.dev,view,nullptr);
        framebuffers_.clear();views_.clear();
        if(compose_pass_)vkDestroyRenderPass(c_.dev,compose_pass_,nullptr);
        compose_pipeline_={};compose_pipeline_layout_={};compose_pool_={};compose_layout_={};compose_sampler_={};compose_pass_={};compose_set_={};source_view_={};
        for(auto s:rendered_)if(s)vkDestroySemaphore(c_.dev,s,nullptr);
        rendered_.clear();images_.clear();
        if(acquired_)vkDestroySemaphore(c_.dev,acquired_,nullptr);
        if(fence_)vkDestroyFence(c_.dev,fence_,nullptr);
        if(pool_)vkDestroyCommandPool(c_.dev,pool_,nullptr);
        if(swapchain_)vkDestroySwapchainKHR(c_.dev,swapchain_,nullptr);
        if(surface_)vkDestroySurfaceKHR(c_.instance,surface_,nullptr);
        if(window_)ANativeWindow_release(window_);
        acquired_={};fence_={};pool_={};cmd_={};swapchain_={};surface_={};window_=nullptr;
        inflight_=false;recreate_=false;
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
        extent_=caps.currentExtent;
        if(extent_.width==UINT32_MAX){
            int w=ANativeWindow_getWidth(window),h=ANativeWindow_getHeight(window);
            if(w<=0||h<=0)return false;
            extent_={std::clamp(uint32_t(w),caps.minImageExtent.width,caps.maxImageExtent.width),
                     std::clamp(uint32_t(h),caps.minImageExtent.height,caps.maxImageExtent.height)};
        }
        if(QuarterTurn(transform_))std::swap(extent_.width,extent_.height);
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
        if(composition_)BuildComposition(core);
        ++rebuilds;
        std::fprintf(stderr,"HULK SWAPCHAIN ready width=%u height=%u images=%u format=%d composition=%u\n",extent_.width,extent_.height,count,int(format_),unsigned(composition_));
        return true;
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
        if(generation!=generation_){Reset();generation_=generation;disabled_=false;}
        if(!window){Reset();++unavailable;return true;}
        if(disabled_)return false;
        try{
            if(recreate_)Reset();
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
            if(result==VK_ERROR_OUT_OF_DATE_KHR||result==VK_ERROR_SURFACE_LOST_KHR){Reset();++unavailable;return true;}
            if(result==VK_SUBOPTIMAL_KHR)recreate_=true;else Check(result,"acquire image");
            Check(vkResetFences(c_.dev,1,&fence_),"reset present fence");
            Check(vkResetCommandBuffer(cmd_,0),"reset present command buffer");
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            Check(vkBeginCommandBuffer(cmd_,&bi),"begin present commands");
            if(composition_)Compose(source,index);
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
            if(result==VK_ERROR_OUT_OF_DATE_KHR||result==VK_ERROR_SURFACE_LOST_KHR){Reset();++unavailable;return true;}
            if(result==VK_SUBOPTIMAL_KHR)recreate_=true;else Check(result,"queue present");
            ++frames;if(composition_)++composed;return true;
        }catch(const std::exception& ex){
            Reset();disabled_=true;++fallbacks;
            std::fprintf(stderr,"HULK SWAPCHAIN fallback reason=%s\n",ex.what());return false;
        }
    }
    std::string Counters()const{
        return " vk_present_composed="+std::to_string(composed)+" vk_present_frames="+std::to_string(frames)+" vk_present_submits="+std::to_string(submits)+
            " vk_present_rebuilds="+std::to_string(rebuilds)+" vk_present_fallbacks="+std::to_string(fallbacks)+
            " vk_present_unavailable="+std::to_string(unavailable)+" vk_present_acquire_us="+std::to_string(acquire_us)+
            " vk_present_queue_us="+std::to_string(present_us)+" vk_present_wait_us="+std::to_string(wait_us);
    }
};
}
#endif
