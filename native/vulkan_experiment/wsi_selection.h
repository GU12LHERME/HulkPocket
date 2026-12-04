#pragma once
#include <vulkan/vulkan.h>
#include <algorithm>
namespace hulkpocket::vkexp {
inline VkCompositeAlphaFlagBitsKHR ChooseCompositeAlpha(VkCompositeAlphaFlagsKHR flags){
    constexpr VkCompositeAlphaFlagBitsKHR choices[]={VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR};
    for(auto c:choices)if(flags&c)return c;
    return VkCompositeAlphaFlagBitsKHR(0);
}
inline VkSurfaceTransformFlagBitsKHR ChooseSurfaceTransform(const VkSurfaceCapabilitiesKHR& caps){
    // Android pre-rotation: match the actual compositor orientation.
    if(caps.supportedTransforms&caps.currentTransform)return caps.currentTransform;
    if(caps.supportedTransforms&VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)return VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    return VkSurfaceTransformFlagBitsKHR(0);
}
inline bool QuarterTurn(VkSurfaceTransformFlagBitsKHR t){
    return t==VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR||t==VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;
}
inline bool KnownRotation(VkSurfaceTransformFlagBitsKHR t){
    return t==VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR||t==VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR||
           t==VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR||t==VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;
}
inline VkExtent2D ChooseSurfaceExtent(const VkSurfaceCapabilitiesKHR& caps,VkSurfaceTransformFlagBitsKHR transform,int w,int h){
    auto extent=caps.currentExtent;
    if(extent.width==UINT32_MAX){
        if(w<=0||h<=0)return {};
        extent={std::clamp(uint32_t(w),caps.minImageExtent.width,caps.maxImageExtent.width),
                std::clamp(uint32_t(h),caps.minImageExtent.height,caps.maxImageExtent.height)};
    }
    if(QuarterTurn(transform))std::swap(extent.width,extent.height);
    return extent;
}
inline bool SurfaceConfigurationChanged(const VkSurfaceCapabilitiesKHR& caps,VkSurfaceTransformFlagBitsKHR transform,
                                        VkExtent2D extent,VkCompositeAlphaFlagBitsKHR alpha,VkImageUsageFlags usage,
                                        int w,int h){
    const auto next=ChooseSurfaceExtent(caps,ChooseSurfaceTransform(caps),w,h);
    return ChooseSurfaceTransform(caps)!=transform||next.width!=extent.width||next.height!=extent.height||
           !(caps.supportedCompositeAlpha&alpha)||(caps.supportedUsageFlags&usage)!=usage;
}
// A repeated recoverable error must not recreate a surface indefinitely.
// A new native window starts a fresh budget; 60 uninterrupted presents renew it.
struct WsiRecoveryBudget {
    unsigned attempts=0,stable=0;
    bool TryRebuild(){stable=0;return ++attempts<=4;}
    void Presented(){if(stable<60&&++stable==60)attempts=0;}
};
inline bool RequiresComposition(VkImageUsageFlags usage,VkCompositeAlphaFlagBitsKHR alpha,VkSurfaceTransformFlagBitsKHR transform){
    return !(usage&VK_IMAGE_USAGE_TRANSFER_DST_BIT)||alpha!=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR||transform!=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
}
}
