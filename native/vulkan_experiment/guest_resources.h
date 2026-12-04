#pragma once
// Checked Xbox resource conversion, independent of the Vulkan device.
#include "gpu/guest_memory.h"
#include "gpu/texture.h"
#include "gpu/vertex.h"
#include "../xbe_bc_decode.h"
#include "../xbe_nv2a_texture.h"
#include <algorithm>
#include <stdexcept>
#include <cstring>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif
namespace hulkpocket::vkexp {
struct TexturePixels {
    uint32_t width=0,height=0;
    std::vector<uint8_t> rgba;
    uint32_t depth=1;
};
// Only integer depth formats have the shared shadow shader's exact range.
inline uint8_t ShadowKind(uint32_t format){
    switch(format){case 0x2a:case 0x2e:return 1;case 0x2c:case 0x30:return 2;default:return 0;}
}
inline void SwapColorChannels(uint8_t* dst,const uint8_t* src,size_t count);
inline TexturePixels GuestTexture(uint32_t header,uint32_t palette=0,uint32_t level=0,uint32_t face=0){
    gpu::TextureDesc d{};
    if(!gpu::Describe(header,d)||!d.depth||(d.cube&&(d.linear||d.width!=d.height||d.depth!=1))||!d.width||!d.height||d.width>4096||d.height>4096)
        throw std::invalid_argument("Unsupported Xbox color texture");
    if(d.depth>1)(void)CheckedVolumeBytes(d);
    const auto& fmt=gpu::Format(d.format);
    if(fmt.host==gpu::Host::None||(fmt.depth&&(!ShadowKind(d.format)||d.cube||d.depth!=1||d.levels!=1||palette)))
        throw std::invalid_argument("Unsupported Xbox texture format");
    if(d.format==0x0b&&!palette)throw std::invalid_argument("Missing Xbox P8 palette");
    // LIN_A8R8G8B8 already has the exact BGRA bytes emitted by the
    // generic Texel decoder. Combine row unpacking and channel conversion.
    // Match its validation and 64 MiB cap; other layouts use the reference.
    if(d.format==0x12&&d.linear&&!d.cube&&d.depth==1&&d.levels==1&&!level&&!face&&
       fmt.host==gpu::Host::BGRA8&&!fmt.depth&&!fmt.swizzled&&!fmt.compressed&&fmt.bits==32&&
       d.pitch>=uint64_t(d.width)*4&&uint64_t(d.pitch)*d.height<=64ull*1024*1024){
        const auto* src=gpu::CheckedGuestRange(d.data,uint64_t(d.pitch)*d.height);
        const size_t row=size_t(d.width)*4;
        std::vector<uint8_t> out(row*d.height);
        if(d.pitch==row)SwapColorChannels(out.data(),src,size_t(d.width)*d.height);
        else for(uint32_t y=0;y<d.height;++y)SwapColorChannels(out.data()+size_t(y)*row,src+size_t(y)*d.pitch,d.width);
        return {d.width,d.height,std::move(out),1};
    }
    std::vector<uint8_t> decoded;uint32_t pitch=0;
    gpu::DecodeGuestLevel(d,level,face,palette,decoded,pitch);
    d.width=std::max(1u,d.width>>level);d.height=std::max(1u,d.height>>level);d.depth=std::max(1u,d.depth>>level);
    if(fmt.compressed)decoded=DecodeXboxBc(d.width,d.height,fmt.host,decoded);
    else if(fmt.depth){
        // DecodeGuestLevel emits normalized float32 depth, not BGRA.
        if(fmt.host!=gpu::Host::R32F||pitch!=d.width*4||decoded.size()!=size_t(d.width)*d.height*4)
            throw std::invalid_argument("Invalid decoded Xbox depth layout");
    }else{
        if(fmt.host!=gpu::Host::BGRA8||pitch!=d.width*4||decoded.size()!=size_t(d.width)*d.height*d.depth*4)
            throw std::invalid_argument("Unsupported decoded Xbox texture layout");
        for(size_t i=0;i<decoded.size();i+=4)std::swap(decoded[i],decoded[i+2]);
    }
    return {d.width,d.height,std::move(decoded),d.depth};
}
inline bool GuestDraw(const gpu::State& state,uint32_t prim,uint32_t first,uint32_t count,uint32_t index_address,gpu::Assembled& out){
    if(count>262144)throw std::invalid_argument("Xbox draw count exceeds bound");
    const auto* indices=index_address?gpu::CheckedGuestRange(index_address,uint64_t(count)*2):nullptr;
    return gpu::Assemble(state,prim,first,count,indices,out);
}
// Separate source/destination storage; preserve alpha and row padding.
inline void SwapColorChannels(uint8_t* dst,const uint8_t* src,size_t count){
    size_t i=0;
#if defined(__ARM_NEON)
    for(;count-i>=16;i+=16){auto p=vld4q_u8(src+i*4);auto r=p.val[0];p.val[0]=p.val[2];p.val[2]=r;vst4q_u8(dst+i*4,p);}
#endif
    for(;i<count;++i){dst[i*4]=src[i*4+2];dst[i*4+1]=src[i*4+1];dst[i*4+2]=src[i*4];dst[i*4+3]=src[i*4+3];}
}
// Compare every visible channel exactly, including alpha. Vectorized
// channel permutation avoids scalar per-pixel work on ARM64. Padding is
// excluded by callers, and the final partial vector never overreads.
inline bool SameSwappedColorRow(const uint8_t* bgra,const uint8_t* rgba,size_t count){
    size_t i=0;
#if defined(__aarch64__) && defined(__ARM_NEON)
    const uint8x16_t order={2,1,0,3,6,5,4,7,10,9,8,11,14,13,12,15};
    for(;count-i>=4;i+=4){
        const auto a=vld1q_u8(bgra+i*4);
        const auto b=vqtbl1q_u8(vld1q_u8(rgba+i*4),order);
        if(vminvq_u8(vceqq_u8(a,b))!=255)return false;
    }
#endif
    for(;i<count;++i){
        const auto* a=bgra+i*4;const auto* b=rgba+i*4;
        if(a[0]!=b[2]||a[1]!=b[1]||a[2]!=b[0]||a[3]!=b[3])return false;
    }
    return true;
}
inline gpu::TextureDesc CheckedColorSurface(const gpu::Surface& target,const uint8_t* pixels,uint32_t width,uint32_t height){
    gpu::TextureDesc d{};
    if(!pixels||!width||!height||width>4096||height>4096||!gpu::DescribeSurface(target,d)||!d.linear||d.format!=0x12||
       d.width!=width||d.height!=height||d.pitch<width*4)
        throw std::invalid_argument("Unsupported Xbox readback surface");
    return d;
}
inline void StoreColor(const gpu::Surface& target,const uint8_t* rgba,uint32_t width,uint32_t height){
    const auto d=CheckedColorSurface(target,rgba,width,height);
    auto* dst=gpu::CheckedGuestRange(d.data,uint64_t(d.pitch)*height);
    for(uint32_t y=0;y<height;++y)SwapColorChannels(dst+size_t(y)*d.pitch,rgba+size_t(y)*width*4,width);
}
inline void StorePackedColor(const gpu::Surface& target,const uint8_t* bgra,uint32_t width,uint32_t height){
    const auto d=CheckedColorSurface(target,bgra,width,height);
    auto* dst=gpu::CheckedGuestRange(d.data,uint64_t(d.pitch)*height);
    if(d.pitch==size_t(width)*4)std::memcpy(dst,bgra,size_t(width)*height*4);
    else for(uint32_t y=0;y<height;++y)std::memcpy(dst+size_t(y)*d.pitch,bgra+size_t(y)*width*4,size_t(width)*4);
}
}
