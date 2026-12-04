#pragma once
#include <vulkan/vulkan.h>
namespace hulkpocket::vkexp {
inline VkCompositeAlphaFlagBitsKHR ChooseCompositeAlpha(VkCompositeAlphaFlagsKHR flags){
    constexpr VkCompositeAlphaFlagBitsKHR choices[]={VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR};
    for(auto c:choices)if(flags&c)return c;
    return VkCompositeAlphaFlagBitsKHR(0);
}
inline VkSurfaceTransformFlagBitsKHR ChooseSurfaceTransform(const VkSurfaceCapabilitiesKHR& caps){
    if(caps.supportedTransforms&VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)return VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    if(caps.supportedTransforms&caps.currentTransform)return caps.currentTransform;
    return VkSurfaceTransformFlagBitsKHR(0);
}
inline bool QuarterTurn(VkSurfaceTransformFlagBitsKHR t){
    return t==VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR||t==VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;
}
inline bool KnownRotation(VkSurfaceTransformFlagBitsKHR t){
    return t==VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR||t==VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR||
           t==VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR||t==VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;
}
inline bool RequiresComposition(VkImageUsageFlags usage,VkCompositeAlphaFlagBitsKHR alpha,VkSurfaceTransformFlagBitsKHR transform){
    return !(usage&VK_IMAGE_USAGE_TRANSFER_DST_BIT)||alpha!=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR||transform!=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
}
}
