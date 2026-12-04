#pragma once
#include "wsi_selection.h"
#include <string>
#include <stdexcept>
namespace hulkpocket::vkexp {
inline constexpr const char* PresentVertexHlsl=R"(
struct Output { float4 pos : SV_Position; [[vk::location(0)]] float2 uv : TEXCOORD0; };
Output main(uint id : SV_VertexID) {
    Output o;
    o.uv=float2((id << 1) & 2,id & 2);
    o.pos=float4(o.uv*2.0-1.0,0.0,1.0);
    return o;
}
)";
inline std::string PresentFragmentHlsl(VkSurfaceTransformFlagBitsKHR transform){
    const char* uv=nullptr;
    switch(transform){
        case VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR: uv="uv";break;
        case VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR: uv="float2(uv.y,1.0-uv.x)";break;
        case VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR: uv="1.0-uv";break;
        case VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR: uv="float2(1.0-uv.y,uv.x)";break;
        default:throw std::invalid_argument("Unsupported presentation transform");
    }
    return std::string("Texture2D<float4> src : register(t0); SamplerState samp : register(s0);\n"
        "float4 main([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target0 { return float4(src.Sample(samp,")+uv+").rgb,1.0); }";
}
}
