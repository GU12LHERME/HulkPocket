#pragma once
#include "vulkan_core.h"
#include "presentation_shaders.h"
namespace hulkpocket::vkexp {
// Shared real composition path for Android WSI and offscreen regression.
// The caller retires all commands before destruction or descriptor rebinding.
class PresentationComposer {
    VulkanDeviceContext& c_;
    VkExtent2D extent_;
    VkFormat format_;
    VkSurfaceTransformFlagBitsKHR transform_;
    const std::vector<VkImage> images_;
    static void Barrier(VkCommandBuffer cmd_,VkImage image,VkImageLayout old,VkImageLayout next,VkAccessFlags src,VkAccessFlags dst,VkPipelineStageFlags before,VkPipelineStageFlags after){
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};b.image=image;b.oldLayout=old;b.newLayout=next;
        b.srcAccessMask=src;b.dstAccessMask=dst;b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        vkCmdPipelineBarrier(cmd_,before,after,0,0,nullptr,0,nullptr,1,&b);
    }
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
    void BuildComposition(VulkanCore& source,VkImageLayout final_layout){
        if(!source.presentation_sampled)throw std::runtime_error("Source image not sampleable");
        VkAttachmentDescription a{};a.format=format_;a.samples=VK_SAMPLE_COUNT_1_BIT;
        a.loadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;a.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        a.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;a.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;a.finalLayout=final_layout;
        VkAttachmentReference ar{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;sub.colorAttachmentCount=1;sub.pColorAttachments=&ar;
        VkSubpassDependency deps[2]{};auto& dep=deps[0];dep.srcSubpass=VK_SUBPASS_EXTERNAL;dep.dstSubpass=0;
        dep.srcStageMask=dep.dstStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;dep.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass=0;deps[1].dstSubpass=VK_SUBPASS_EXTERNAL;deps[1].srcStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;deps[1].srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstStageMask=final_layout==VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL?VK_PIPELINE_STAGE_TRANSFER_BIT:VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
        deps[1].dstAccessMask=final_layout==VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL?VK_ACCESS_TRANSFER_READ_BIT:0;
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};rp.attachmentCount=1;rp.pAttachments=&a;rp.subpassCount=1;rp.pSubpasses=&sub;rp.dependencyCount=2;rp.pDependencies=deps;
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
public:
    void Record(VkCommandBuffer cmd_,VulkanCore& source,uint32_t index){
        if(source_view_!=source.target.view){
            VkDescriptorImageInfo image{};image.imageView=source.target.view;image.imageLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            VkDescriptorImageInfo sampler{};sampler.sampler=compose_sampler_;
            VkWriteDescriptorSet wr[2]{};
            for(auto& w:wr){w.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;w.dstSet=compose_set_;w.descriptorCount=1;}
            wr[0].dstBinding=2;wr[0].descriptorType=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;wr[0].pImageInfo=&image;
            wr[1].dstBinding=6;wr[1].descriptorType=VK_DESCRIPTOR_TYPE_SAMPLER;wr[1].pImageInfo=&sampler;
            vkUpdateDescriptorSets(c_.dev,2,wr,0,nullptr);source_view_=source.target.view;
        }
        Barrier(cmd_,source.target.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};bi.renderPass=compose_pass_;bi.framebuffer=framebuffers_.at(index);bi.renderArea={{0,0},extent_};
        vkCmdBeginRenderPass(cmd_,&bi,VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(cmd_,VK_PIPELINE_BIND_POINT_GRAPHICS,compose_pipeline_);
        vkCmdBindDescriptorSets(cmd_,VK_PIPELINE_BIND_POINT_GRAPHICS,compose_pipeline_layout_,0,1,&compose_set_,0,nullptr);
        vkCmdDraw(cmd_,3,1,0,0);vkCmdEndRenderPass(cmd_);
        Barrier(cmd_,source.target.image,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_SHADER_READ_BIT,VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    }

    PresentationComposer(VulkanDeviceContext& c,VkExtent2D extent,VkFormat format,VkSurfaceTransformFlagBitsKHR transform,const std::vector<VkImage>& images):
        c_(c),extent_(extent),format_(format),transform_(transform),images_(images){}
    PresentationComposer(const PresentationComposer&)=delete;
    void Init(VulkanCore& source,VkImageLayout final_layout=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR){BuildComposition(source,final_layout);}
    ~PresentationComposer(){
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

    }
};
}
