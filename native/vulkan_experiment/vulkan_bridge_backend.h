#pragma once
#include "vulkan_core.h"
#include "android_swapchain.h"
#include "gpu/backend.h"
#include "gpu/guest_memory.h"
#include <set>
namespace hulkpocket::vkexp {
// First real Backend ABI integration. Synchronous, offscreen and strict:
// unsupported guest commands fail rather than silently corrupting frames.
// Surface facts for rejection messages, so one device report names the
// exact format/extent the title used (diagnostic text only).
inline std::string SurfaceText(const gpu::Surface& s){
    gpu::TextureDesc d{};char b[160];
    if(!s.header||!gpu::DescribeSurface(s,d)){
        std::snprintf(b,sizeof(b)," [header=%08X format=%08X undescribed]",s.header,s.format);return b;
    }
    std::snprintf(b,sizeof(b)," [header=%08X fmt=%02X linear=%d %ux%u pitch=%u levels=%u depth=%u data=%08X]",
        s.header,d.format,int(d.linear),d.width,d.height,d.pitch,d.levels,d.depth,d.data);
    return b;
}
class VulkanBridgeBackend final:public gpu::Backend {
    VulkanCore core_;
#ifdef __ANDROID__
    std::unique_ptr<AndroidSwapchain> window_presenter_;
#endif
    bool shared_device_=true;
    gpu::Surface target_{};
    uint32_t address_=0,pitch_=0,presented_frames_=0;
    struct DepthBacking {
        uint32_t header=0,address=0,pitch=0;bool depth_valid=false,stencil_valid=false;
        // Populated only after an explicit CPU synchronization. Until
        // depth uploads exist, reject writes rather than lose CPU changes.
        std::vector<uint32_t> guest_mirror;
        // The guest copy matched the mirror since the last present or readback.
        bool verified=false;
    };
    std::array<DepthBacking,VulkanCore::DepthSlots> depth_backings_{};
    unsigned depth_slot_=0;
    bool depth_valid_=false,stencil_valid_=false,rotated_=false;
    // Auxiliary color-only render targets. Thunderclap measured the title's
    // gameplay effects using 320x240 and two 160x120 targets (blur chain) plus
    // a 640x480 copy; the main core is fixed to the framebuffer extent with its
    // depth slots and rotation. Each extent has separate framebuffer resources;
    // by default all cores share one logical device and image allocator;
    // data moves through checked guest memory (the main frame is written back
    // when an auxiliary target is entered, the auxiliary color when it is left),
    // so the main core's textures see effect results through the content cache.
    // Depth/stencil use on an auxiliary target is rejected explicitly.
    struct AuxTarget {std::unique_ptr<VulkanCore> core;gpu::Surface target{};uint32_t address=0,pitch=0;bool dirty=false;};
    std::map<std::pair<uint32_t,uint32_t>,AuxTarget> aux_;
    AuxTarget* active_aux_=nullptr;
    uint64_t aux_entries_=0;
    uint64_t full_copy_overwrites_=0,full_copy_readbacks_avoided_=0,full_copy_readback_bytes_avoided_=0,bulk_color_copies_=0;
    struct CopiedColor {uint32_t address=0,pitch=0,width=0,height=0;uint64_t serial=0;};
    std::array<CopiedColor,16> copied_colors_{};unsigned copied_next_=0;
    bool DynamicColor(const gpu::TextureDesc& d)const{
        if(!shared_device_||!d.linear||d.format!=0x12||d.cube||d.depth!=1||d.levels!=1)return false;
        // Only exact previously observed render/copy destinations, not a
        // heuristic based on image size. A reused address may miss cache,
        // but still goes through the identical checked decoder.
        for(const auto& [extent,a]:aux_)if(a.core&&a.target.header&&a.address==d.data&&a.pitch==d.pitch&&a.core->W==d.width&&a.core->H==d.height)return true;
        for(const auto& c:copied_colors_)if(c.serial&&c.address==d.data&&c.pitch==d.pitch&&c.width==d.width&&c.height==d.height)return true;
        return false;
    }
    bool TryGpuColorTexture(VulkanCore& dst,const gpu::TextureDesc& d,unsigned stage,uint32_t palette){
        if(!shared_device_||palette||!d.linear||d.format!=0x12||d.cube||d.depth!=1||d.levels!=1)return false;
        auto use=[&](VulkanCore& source){
            if(&source==&dst||!source.MatchesGuestColor(d))return false;
            // Source is settled and matches guest RAM. Target/EnterAux/Copy
            // always finish the active consumer before any source mutation.
            dst.SnapshotColorTextureFrom(source,stage,true);return true;
        };
        if(target_.header&&address_==d.data&&pitch_==d.pitch&&use(core_))return true;
        for(auto& [extent,a]:aux_)if(a.core&&a.target.header&&a.address==d.data&&a.pitch==d.pitch&&use(*a.core))return true;
        // Full exact CopyRects from the current main image. A new main
        // generation, partial copy, CPU change or address reuse falls back
        // to the ordinary checked decoder. No deferred guest writeback.
        for(const auto& c:copied_colors_)if(c.serial&&c.serial==core_.color_serial&&c.address==d.data&&c.pitch==d.pitch&&
            c.width==d.width&&c.height==d.height){
            if(&core_==&dst){if(!core_.MatchesGuestColor(d))return false;dst.SnapshotColorTextureFrom(core_,stage,true);return true;}
            return use(core_);
        }
        return false;
    }
    bool AuxExtent(const gpu::Surface& s,gpu::TextureDesc& d)const{
        return s.header&&gpu::DescribeSurface(s,d)&&d.linear&&d.format==0x12&&d.depth==1&&d.levels==1&&
               d.width&&d.height&&(d.width!=core_.W||d.height!=core_.H)&&d.width<=core_.W&&d.height<=core_.H&&
               d.pitch>=uint64_t(d.width)*4;
    }
    void StoreAux(AuxTarget& a){
        if(a.dirty&&a.core&&a.core->frame_valid)a.core->StoreGuestColor(a.target,VulkanCore::ReadReason::AuxGuest);
        // Even a copy-only consumer must finish before another core can
        // modify or park the source attachment referenced in its commands.
        if(a.core)a.core->FlushBatch();
        a.dirty=false;
    }
    // Leave the active auxiliary target: its color becomes visible in guest memory.
    void SettleAux(){
        if(!active_aux_)return;
        auto& a=*active_aux_;active_aux_=nullptr;
        StoreAux(a);
    }
    AuxTarget& EnterAux(const gpu::Surface& s,const gpu::TextureDesc& d){
        const uint64_t bytes=uint64_t(d.pitch)*d.height;
        gpu::CheckedGuestRange(d.data,bytes);
        if(DepthOverlap(d.data,bytes)||(target_.header&&Overlap(d.data,bytes,address_,uint64_t(pitch_)*core_.H)))
            throw std::logic_error("Vulkan auxiliary target aliases main color or depth");
        auto& a=aux_[{d.width,d.height}];
        const bool reenter=active_aux_!=&a;
        if(reenter){
            SettleAux();
            // Effects sample the main frame through guest memory.
            if(target_.header&&core_.frame_valid)Writeback(VulkanCore::ReadReason::AuxEntry);
            core_.FlushBatch();
            ++aux_entries_;
        }
        if(!a.core){a.core=std::make_unique<VulkanCore>();a.core->merge_passes=shared_device_;a.core->Init(d.width,d.height,shared_device_?core_.context:nullptr);}
        if(a.target.header!=s.header||a.address!=d.data||a.pitch!=d.pitch){
            StoreAux(a);
            if(shared_device_&&a.target.header)
                a.core->SwitchAuxColor(a.address,a.pitch,d.data,d.pitch,gpu::CheckedGuestRange(d.data,bytes));
            else{a.core->FlushBatch();a.core->frame_valid=false;a.core->readback_valid=false;}
            a.target=s;a.address=d.data;a.pitch=d.pitch;
        }else if(shared_device_&&reenter)a.core->VerifyAuxColor(gpu::CheckedGuestRange(d.data,bytes),d.pitch);
        active_aux_=&a;
        return a;
    }
    void EnsureAuxColor(AuxTarget& a){
        if(a.core->frame_valid)return;
        a.core->RestoreColor(gpu::CheckedGuestRange(a.address,uint64_t(a.pitch)*a.core->H),a.pitch,shared_device_);
    }
    void ClearAux(const gpu::TextureDesc& d,const gpu::State& s,uint32_t count,const uint8_t* rects,uint32_t flags,uint32_t color){
        if(flags&3)throw std::logic_error("Vulkan auxiliary target depth/stencil clear unsupported: flags="+
            std::to_string(flags)+SurfaceText(s.rt));
        std::vector<VkClearRect> regions;
        for(unsigned i=0;i<count;++i){
            int32_t r[4];std::memcpy(r,rects+size_t(i)*16,16);
            if(r[0]<0||r[1]<0||r[2]<r[0]||r[3]<r[1]||uint32_t(r[2])>d.width||uint32_t(r[3])>d.height)
                throw std::invalid_argument("Vulkan clear rectangle outside auxiliary target");
            if(r[2]!=r[0]&&r[3]!=r[1])regions.push_back({{{r[0],r[1]},{uint32_t(r[2]-r[0]),uint32_t(r[3]-r[1])}},0,1});
        }
        if(count&&regions.empty())return;
        auto& a=EnterAux(s.rt,d);
        if(!count&&(flags&0xf0)==0xf0&&!a.core->frame_valid)a.core->ClearFrame(0xf3,color,1,0,regions);
        else{EnsureAuxColor(a);a.core->ClearFrame(flags,color,1,0,regions);}
        a.dirty=true;
    }
    void DrawAux(const gpu::TextureDesc& d,const gpu::State& in,const gpu::Assembled& as){
        // Without a depth surface there is no depth or stencil test: D3D
        // ignores ZENABLE/STENCILENABLE then, and the XDK SetRenderTarget
        // writes NV097 depth/stencil test enable 0 itself (RP6 f22580f, the
        // 320x240 bloom target with zeta offset 0). The render states stay
        // in the guest mirror for the next depth-bound target, so only this
        // draw's copy drops them. A bound depth surface keeps the rejection.
        std::unique_ptr<gpu::State> no_depth;
        if(!in.zs.header&&(in.rs[gpu::kRsZEnable]||in.rs[gpu::kRsStencilEnable])){
            no_depth=std::make_unique<gpu::State>(in);
            no_depth->rs[gpu::kRsZEnable]=no_depth->rs[gpu::kRsStencilEnable]=0;
        }
        const gpu::State& s=no_depth?*no_depth:in;
        if(s.rs[gpu::kRsZEnable]||s.rs[gpu::kRsStencilEnable])
            throw std::logic_error("Vulkan auxiliary target with depth/stencil test unsupported: zenable="+
                std::to_string(s.rs[gpu::kRsZEnable])+" stencil="+std::to_string(s.rs[gpu::kRsStencilEnable])+SurfaceText(s.rt));
        auto& a=EnterAux(s.rt,d);
        auto& c=*a.core;
        EnsureAuxColor(a);
        const bool screen=(s.vs&&!s.vs->program.empty())||(!(s.vs_handle&1)&&(s.vs_handle&0xe)==4);
        (void)GuestViewRegion(s,c.W,c.H,screen);
        for(unsigned i=0;i<4;++i)if(s.textures[i]){
            gpu::TextureDesc t{};
            if(!gpu::Describe(s.textures[i],t)||!t.depth)throw std::logic_error("Vulkan bridge requires supported color texture");
            const auto bytes=t.depth>1?CheckedVolumeBytes(t):gpu::TotalSize(t);
            if(Overlap(t.data,bytes,a.address,uint64_t(a.pitch)*c.H))
                throw std::logic_error("Vulkan auxiliary target sampled while rendering to it");
            if(DepthOverlap(t.data,bytes))throw std::logic_error("Vulkan depth texture on auxiliary target unsupported");
            uint32_t palette=s.palettes[i]?gpu::PhysicalResourceAddress(gpu::ReadGuest32(uint64_t(s.palettes[i])+4)):0;
            if(!TryGpuColorTexture(c,t,i,palette))c.UploadGuestTexture(s.textures[i],i,palette,DynamicColor(t));
            c.SetSampler(i,s);
        }
        c.Draw({},false,false,false,false,&s,false,&as,true,true,true);
        a.dirty=true;
    }
    struct SavedColor {uint32_t address=0,pitch=0;};
    std::array<SavedColor,16> saved_{};unsigned saved_next_=0;
    bool Saved(uint32_t address,uint32_t pitch)const{
        return std::any_of(saved_.begin(),saved_.end(),[&](const auto& e){return e.address==address&&e.pitch==pitch;});
    }
    static bool Overlap(uint32_t a,uint64_t n,uint32_t b,uint64_t m){
        return uint64_t(a)<uint64_t(b)+m&&uint64_t(b)<uint64_t(a)+n;
    }
    bool DepthOverlap(uint32_t address,uint64_t bytes)const{
        return std::any_of(depth_backings_.begin(),depth_backings_.end(),[&](const auto& d){
            return d.header&&Overlap(address,bytes,d.address,uint64_t(d.pitch)*core_.H);
        });
    }
    void VerifyDepthMirror(unsigned slot)const{
        const auto& e=depth_backings_[slot];
        if(e.guest_mirror.empty())return;
        const auto* guest=gpu::CheckedGuestRange(e.address,uint64_t(e.pitch)*core_.H);
        for(unsigned y=0;y<core_.H;++y)
            if(std::memcmp(guest+size_t(y)*e.pitch,e.guest_mirror.data()+size_t(y)*core_.W,size_t(core_.W)*4))
                throw std::logic_error("Vulkan CPU depth writes not integrated");
    }
    // Draws verify a mirrored depth backing at most once per frame; every
    // present verifies all of them and every readback verifies its slot, so
    // a CPU depth write still stops the session (by the end of the frame
    // instead of at the next draw). Verifying the full 1.2 MB guest depth on
    // every depth draw cost up to ~14 ms per frame in heavy scenes (RP6 8dd8d21).
    void VerifyDepthMirrorOnce(unsigned slot){
        auto& e=depth_backings_[slot];
        if(e.verified||e.guest_mirror.empty())return;
        VerifyDepthMirror(slot);e.verified=true;
    }
    void VerifyAllDepthMirrors(){
        for(unsigned slot=0;slot<depth_backings_.size();++slot){
            VerifyDepthMirror(slot);depth_backings_[slot].verified=false;
        }
    }
    void ReadbackDepth(unsigned slot){
        auto& e=depth_backings_[slot];
        if(!(slot==depth_slot_?depth_valid_&&stencil_valid_:e.depth_valid&&e.stencil_valid))
            throw std::logic_error("Vulkan depth readback requires full depth and stencil initialization");
        VerifyDepthMirror(slot);
        auto* guest=gpu::CheckedGuestRange(e.address,uint64_t(e.pitch)*core_.H);
        auto pixels=core_.ReadDepthStencil(slot);
        for(unsigned y=0;y<core_.H;++y)
            std::memcpy(guest+size_t(y)*e.pitch,pixels.data()+size_t(y)*core_.W,size_t(core_.W)*4);
        e.guest_mirror=std::move(pixels);e.verified=true;
    }
    void Depth(const gpu::Surface& s){
        gpu::TextureDesc d{};
        if(!s.header||!gpu::DescribeSurface(s,d)||!d.linear||d.format!=0x2e||d.width!=core_.W||d.height!=core_.H||d.pitch<uint64_t(d.width)*4)
            throw std::logic_error("Unsupported Vulkan depth target");
        gpu::CheckedGuestRange(d.data,uint64_t(d.pitch)*d.height);
        if(target_.header&&Overlap(d.data,uint64_t(d.pitch)*core_.H,address_,uint64_t(pitch_)*core_.H))
            throw std::logic_error("Vulkan color/depth target overlap");
        for(const auto& color:saved_)if(color.pitch&&Overlap(d.data,uint64_t(d.pitch)*core_.H,color.address,uint64_t(color.pitch)*core_.H))
            throw std::logic_error("Vulkan depth target aliases saved color");
        unsigned slot=VulkanCore::DepthSlots,unused=VulkanCore::DepthSlots;
        for(unsigned i=0;i<depth_backings_.size();++i){
            const auto& e=depth_backings_[i];
            if(!e.header){if(unused==VulkanCore::DepthSlots)unused=i;continue;}
            if(e.address==d.data&&e.pitch==d.pitch){slot=i;continue;}
            if(e.header==s.header||Overlap(e.address,uint64_t(e.pitch)*core_.H,d.data,uint64_t(d.pitch)*core_.H))
                throw std::logic_error("Vulkan depth backing mutation or partial alias");
        }
        if(slot==VulkanCore::DepthSlots){
            if(unused==VulkanCore::DepthSlots)throw std::logic_error("Vulkan depth attachment pool exhausted");
            slot=unused;
        }
        VerifyDepthMirrorOnce(slot);
        if(slot!=depth_slot_){
            core_.SelectDepthAttachment(slot);
            auto& previous=depth_backings_[depth_slot_];
            previous.depth_valid=depth_valid_;previous.stencil_valid=stencil_valid_;
            depth_slot_=slot;
            depth_valid_=depth_backings_[slot].depth_valid;
            stencil_valid_=depth_backings_[slot].stencil_valid;
        }
        auto& backing=depth_backings_[slot];
        if(!backing.header){
            backing={s.header,d.data,d.pitch,false,false};
            depth_valid_=stencil_valid_=false;
        }
    }
    void Target(const gpu::Surface& s){
        SettleAux();
        gpu::TextureDesc d{};
        if(!s.header||!gpu::DescribeSurface(s,d)||!d.linear||d.format!=0x12||
           d.width!=core_.W||d.height!=core_.H||d.depth!=1||d.levels!=1||d.pitch<uint64_t(d.width)*4)
            throw std::invalid_argument("Unsupported Vulkan bridge target"+SurfaceText(s)+
                " framebuffer="+std::to_string(core_.W)+"x"+std::to_string(core_.H));
        gpu::CheckedGuestRange(d.data,uint64_t(d.pitch)*d.height);
        if(DepthOverlap(d.data,uint64_t(d.pitch)*core_.H))
            throw std::logic_error("Vulkan color target aliases depth");
        if(target_.header&&(address_!=d.data||pitch_!=d.pitch)){
            if(target_.header==s.header)
                throw std::logic_error("Vulkan same-header backing change requires verified rotation");
            if(Overlap(d.data,uint64_t(d.pitch)*core_.H,address_,uint64_t(pitch_)*core_.H))
                throw std::logic_error("Vulkan partial color target alias");
            // Finish and store the previous target before reusing the image.
            // An untouched rotated backing already resides in guest memory.
            if(core_.frame_valid)Writeback(VulkanCore::ReadReason::TargetSwitch);
            core_.FlushBatch();
            core_.frame_valid=false;core_.readback_valid=false;rotated_=true;
        }
        target_=s;address_=d.data;pitch_=d.pitch;
    }
    // Rotation changes color backing, not the shared depth attachment.
    // The Vulkan images still have their initialized layouts after a swap.
    // Restore only a backing previously written to checked guest memory.
    void EnsureColor(){
        if(core_.frame_valid)return;
        if(!rotated_||!Saved(address_,pitch_))
            throw std::logic_error("Vulkan rotation has no saved color");
        const auto* pixels=gpu::CheckedGuestRange(address_,uint64_t(pitch_)*core_.H);
        core_.frame_valid=true;
        try{core_.ReplaceColor(pixels,pitch_);}
        catch(...){core_.frame_valid=false;throw;}
        rotated_=false;
    }
    void RememberSavedColor(){
        if(!Saved(address_,pitch_)){
            // Invalidate overlapping older layouts; never restore a
            // differently pitched or partially aliased saved backing.
            for(auto& e:saved_)if(e.pitch&&Overlap(e.address,uint64_t(e.pitch)*core_.H,address_,uint64_t(pitch_)*core_.H))e={};
            saved_[saved_next_++%saved_.size()]={address_,pitch_};
        }
    }
    void Writeback(VulkanCore::ReadReason reason=VulkanCore::ReadReason::Other){
        if(!target_.header)throw std::logic_error("No initialized Vulkan target");
        EnsureColor();
        core_.StoreGuestColor(target_,reason);
        RememberSavedColor();
    }
public:
    // Legacy independent-device mode remains available for reference tests.
    explicit VulkanBridgeBackend(bool shared_device=true):shared_device_(shared_device){}
    bool Init(uint32_t w,uint32_t h)override{core_.merge_passes=shared_device_;core_.Init(w,h,{},shared_device_?VulkanCore::MaxBatchLimit:VulkanCore::BatchLimit);return true;}
    void Clear(const gpu::State& s,uint32_t count,const uint8_t* rects,uint32_t flags,uint32_t color,float z,uint32_t stencil)override{
        if(count>4096||(count&&!rects))throw std::invalid_argument("Invalid Vulkan clear rectangles");
        if(gpu::TextureDesc aux{};AuxExtent(s.rt,aux)){ClearAux(aux,s,count,rects,flags,color);return;}
        std::vector<VkClearRect> regions;
        for(unsigned i=0;i<count;++i){
            int32_t r[4];std::memcpy(r,rects+size_t(i)*16,16);
            if(r[0]<0||r[1]<0||r[2]<r[0]||r[3]<r[1]||uint32_t(r[2])>core_.W||uint32_t(r[3])>core_.H)
                throw std::invalid_argument("Vulkan clear rectangle outside target");
            if(r[2]!=r[0]&&r[3]!=r[1])regions.push_back({{{r[0],r[1]},{uint32_t(r[2]-r[0]),uint32_t(r[3]-r[1])}},0,1});
        }
        if(count&&regions.empty())return;
        Target(s.rt);
        if(flags&3)Depth(s.zs);
        const auto requested=flags;
        const bool full_color=!count&&(flags&0xf0)==0xf0;
        if(!core_.frame_valid&&rotated_&&!full_color)EnsureColor();
        if(count&&!core_.frame_valid)throw std::logic_error("Partial Vulkan clear before full initialization");
        const bool rotated_full=!core_.frame_valid&&rotated_&&full_color;
        if(rotated_full){
            // No need to upload old color when all of it will be replaced.
            // LOAD pass preserves depth/stencil unless explicitly cleared.
            core_.frame_valid=true;
        }else if(!core_.frame_valid){
            if(!full_color)throw std::logic_error("Vulkan frame requires full color clear");
            if(!(flags&1))z=1;
            if(!(flags&2))stencil=0;
            flags|=3; // first initialization only
        }
        try{core_.ClearFrame(flags,color,z,stencil,regions);}
        catch(...){if(rotated_full)core_.frame_valid=false;throw;}
        rotated_=false;
        // A partial clear cannot prove the untouched attachment initialized.
        if(!count&&(requested&1))depth_valid_=true;
        if(!count&&(requested&2))stencil_valid_=true;
    }
    // The bridge and core execute on the owning thread. Core copies the
    // vertex/index bytes into its per-draw upload slot before returning.
    // Do not retain any pointers into the caller's Assembled.
    void Draw(const gpu::State& s,uint32_t prim,uint32_t start,uint32_t count,const uint8_t* indices)override{
        gpu::Assembled a{};
        if(!gpu::Assemble(s,prim,start,count,indices,a))return;
        DrawAssembled(s,prim,start,count,indices,a);
    }
    void DrawAssembled(const gpu::State& s,uint32_t,uint32_t,uint32_t,const uint8_t*,const gpu::Assembled& a)override{
        if(!a.vertex_count||!(a.regs&1)||!a.buffer_count)
            throw std::invalid_argument("Invalid prepared Vulkan geometry");
        if(gpu::TextureDesc aux{};AuxExtent(s.rt,aux)){DrawAux(aux,s,a);return;}
        Target(s.rt);
        EnsureColor();
        const bool screen=(s.vs&&!s.vs->program.empty())||(!(s.vs_handle&1)&&(s.vs_handle&0xe)==4);
        (void)GuestViewRegion(s,core_.W,core_.H,screen);
        if(s.rs[gpu::kRsZEnable]||s.rs[gpu::kRsStencilEnable])Depth(s.zs);
        if(s.rs[gpu::kRsZEnable]&&!depth_valid_)throw std::logic_error("Vulkan depth requires clear");
        if(s.rs[gpu::kRsStencilEnable]&&!stencil_valid_)throw std::logic_error("Vulkan stencil requires clear");
        for(unsigned i=0;i<4;++i)if(s.textures[i]){
            gpu::TextureDesc d{};
            if(!gpu::Describe(s.textures[i],d)||!d.depth||(d.cube&&(d.linear||d.depth!=1||d.width!=d.height||d.width>4096)))
                throw std::logic_error("Vulkan bridge requires supported color texture");
            auto bytes=d.depth>1?CheckedVolumeBytes(d):gpu::TotalSize(d);
            if(DepthOverlap(d.data,bytes)){
                unsigned slot=VulkanCore::DepthSlots;
                for(unsigned k=0;k<depth_backings_.size();++k){
                    const auto& e=depth_backings_[k];
                    if(e.header&&e.address==d.data&&e.pitch==d.pitch){slot=k;break;}
                }
                if(slot==VulkanCore::DepthSlots||!d.linear||d.format!=0x2e||d.cube||d.depth!=1||d.levels!=1||
                    d.width!=core_.W||d.height!=core_.H||s.palettes[i])
                    throw std::logic_error("Unsupported Vulkan partial or reinterpreted depth texture alias");
                if(!(slot==depth_slot_?depth_valid_:depth_backings_[slot].depth_valid))
                    throw std::logic_error("Vulkan depth snapshot requires guest depth clear");
                // Match reference's rule against sampling the attachment
                // while depth/stencil tests use it in the same draw.
                if(slot==depth_slot_&&(s.rs[gpu::kRsZEnable]||s.rs[gpu::kRsStencilEnable]))
                    throw std::logic_error("Vulkan simultaneous depth test and sampling unsupported");
                VerifyDepthMirrorOnce(slot);
                core_.SnapshotDepthTexture(i,slot);
                core_.SetSampler(i,s);
                continue;
            }
            bool alias=uint64_t(d.data)<uint64_t(address_)+uint64_t(pitch_)*core_.H&&
                       uint64_t(address_)<uint64_t(d.data)+bytes;
            if(alias){
                if(!d.linear||d.format!=0x12||d.data!=address_||d.pitch!=pitch_||
                   d.width!=core_.W||d.height!=core_.H||d.levels!=1||s.palettes[i])
                    throw std::logic_error("Unsupported Vulkan partial or reinterpreted target texture alias");
                core_.SnapshotColorTexture(i);
            }else{
                uint32_t palette=s.palettes[i]?gpu::PhysicalResourceAddress(gpu::ReadGuest32(uint64_t(s.palettes[i])+4)):0;
                if(!TryGpuColorTexture(core_,d,i,palette))core_.UploadGuestTexture(s.textures[i],i,palette,DynamicColor(d));
            }
            core_.SetSampler(i,s);
        }
        core_.Draw({},false,false,false,false,&s,false,&a,true,true,true);
    }
    void Copy(const gpu::Surface& src,const gpu::Surface& dst,uint32_t count,uint32_t rects,uint32_t points,float kx,float ky)override{
        if(kx!=1.f||ky!=1.f||count>4096||(count&&!rects)||(!count&&(rects||points)))
            throw std::invalid_argument("Unsupported Vulkan scaled or malformed copy");
        auto describe=[](const gpu::Surface& s){
            gpu::TextureDesc d{};
            if(!gpu::DescribeSurface(s,d)||!d.linear||d.format!=0x12||d.depth!=1||d.levels!=1||
               !d.width||!d.height||d.width>4096||d.height>4096||d.pitch<uint64_t(d.width)*4||
               uint64_t(d.pitch)*d.height>64*1024*1024)
                throw std::invalid_argument("Unsupported Vulkan copy surface"+SurfaceText(s));
            gpu::CheckedGuestRange(d.data,uint64_t(d.pitch)*d.height);
            return d;
        };
        SettleAux();
        auto a=describe(src),b=describe(dst);
        struct Region{uint32_t x,y,w,h,dx,dy;};
        std::vector<Region> regions;
        const auto* rp=count?gpu::CheckedGuestRange(rects,uint64_t(count)*16):nullptr;
        const auto* dp=points?gpu::CheckedGuestRange(points,uint64_t(count)*8):nullptr;
        for(unsigned i=0;i<(count?count:1);++i){
            int32_t r[4]={0,0,int32_t(a.width),int32_t(a.height)};
            if(rp)std::memcpy(r,rp+size_t(i)*16,16);
            int32_t d[2]={r[0],r[1]};
            if(dp)std::memcpy(d,dp+size_t(i)*8,8);
            if(r[0]<0||r[1]<0||r[2]<r[0]||r[3]<r[1]||uint32_t(r[2])>a.width||uint32_t(r[3])>a.height||
               d[0]<0||d[1]<0||uint64_t(d[0])+uint32_t(r[2]-r[0])>b.width||
               uint64_t(d[1])+uint32_t(r[3]-r[1])>b.height)
                throw std::invalid_argument("Vulkan copy rectangle outside surface");
            if(r[0]!=r[2]&&r[1]!=r[3])regions.push_back({uint32_t(r[0]),uint32_t(r[1]),uint32_t(r[2]-r[0]),
                uint32_t(r[3]-r[1]),uint32_t(d[0]),uint32_t(d[1])});
        }
        if(regions.empty())return;
        auto overlap=[](uint32_t x,uint64_t n,uint32_t y,uint64_t m){
            return uint64_t(x)<uint64_t(y)+m&&uint64_t(y)<uint64_t(x)+n;
        };
        auto active=[&](const gpu::TextureDesc& d){
            if(!target_.header||!overlap(d.data,uint64_t(d.pitch)*d.height,address_,uint64_t(pitch_)*core_.H))return false;
            if(d.data!=address_||d.pitch!=pitch_||d.width!=core_.W||d.height!=core_.H){
                char b[128];std::snprintf(b,sizeof(b),": copy %08X pitch=%u %ux%u, target %08X pitch=%u %ux%u",
                    d.data,d.pitch,d.width,d.height,address_,pitch_,core_.W,core_.H);
                throw std::logic_error(std::string("Unsupported Vulkan partial target alias")+b);
            }
            EnsureColor();
            return true;
        };
        if(DepthOverlap(a.data,uint64_t(a.pitch)*a.height)||DepthOverlap(b.data,uint64_t(b.pitch)*b.height))
            throw std::logic_error("Vulkan copy aliases depth");
        bool from_target=active(a),to_target=active(b);
        const bool spans_overlap=overlap(a.data,uint64_t(a.pitch)*a.height,b.data,uint64_t(b.pitch)*b.height);
        // A single complete overwrite from independent checked guest RAM
        // cannot observe any previous destination color. The destination
        // padding is untouched, just as with StoreGuestColor. Preserve all
        // partial/overlapping paths, depth/stencil and guest publication.
        const bool full_overwrite=shared_device_&&to_target&&!from_target&&!spans_overlap&&regions.size()==1&&
            !regions.front().dx&&!regions.front().dy&&regions.front().w==b.width&&regions.front().h==b.height;
        if(full_overwrite){
            core_.FlushBatch();
            ++full_copy_overwrites_;
            if(!core_.readback_valid){
                ++full_copy_readbacks_avoided_;
                full_copy_readback_bytes_avoided_+=uint64_t(core_.W)*core_.H*4;
            }
        }else if(from_target||to_target)Writeback(VulkanCore::ReadReason::CopyRects);
        const auto* source=gpu::CheckedGuestRange(a.data,uint64_t(a.pitch)*a.height);
        auto* dest=gpu::CheckedGuestRange(b.data,uint64_t(b.pitch)*b.height);
        // Snapshot before any write only when the complete backing spans
        // overlap. Otherwise the checked source remains unchanged for every
        // rectangle. Keep destination pitch padding untouched in both cases.
        std::vector<uint8_t> snapshot;
        if(spans_overlap){
            snapshot.assign(source,source+size_t(a.pitch)*a.height);
            source=snapshot.data();
        }
        for(auto r:regions){
            const size_t row_bytes=size_t(r.w)*4;
            if(!r.x&&!r.dx&&a.pitch==row_bytes&&b.pitch==row_bytes){
                std::memcpy(dest+size_t(r.dy)*b.pitch,source+size_t(r.y)*a.pitch,row_bytes*r.h);
                ++bulk_color_copies_;
            }else for(unsigned y=0;y<r.h;++y)
                std::memcpy(dest+size_t(r.dy+y)*b.pitch+size_t(r.dx)*4,
                            source+size_t(r.y+y)*a.pitch+size_t(r.x)*4,row_bytes);
        }
        if(to_target){
            core_.ReplaceColor(dest,b.pitch);
            if(full_overwrite)RememberSavedColor();
        }
        if(shared_device_&&from_target&&!to_target&&regions.size()==1&&a.width==b.width&&a.height==b.height){
            const auto& r=regions.front();
            if(!r.x&&!r.y&&!r.dx&&!r.dy&&r.w==a.width&&r.h==a.height)
                copied_colors_[copied_next_++%copied_colors_.size()]={b.data,b.pitch,b.width,b.height,core_.color_serial};
        }
    }
    // Cumulative cache and submission counters for the compact PERF report.
    std::string PerfCounters()const{
        // Effect targets draw on their own cores, outside t_coredraw_ms.
        uint64_t aux_draw_us=0,aux_submit_us=0;
        for(const auto& [extent,a]:aux_)if(a.core){aux_draw_us+=a.core->us_draw;aux_submit_us+=a.core->us_submit;}
        // Keep legacy main-core fields for comparisons; total fields include every live auxiliary core.
        uint64_t submits=0,batches=0,reads=0,depth_reads=0,decodes=0,tex_hits=0,raw_hits=0,evictions=0;
        uint64_t buffer_bytes=0,image_bytes=0,reserved=0,blocks=0,host_tex=0,desc_copies=0,desc_calls=0,entries=0;
        uint64_t gpu_copies=0,gpu_reuses=0,gpu_bytes=0,guest_mismatches=0,mirror_bytes=0;
        uint64_t passes=0,pass_reuses=0,binds=0,fence_us=0,viewport_skips=0,scissor_skips=0,blend_skips=0;
        uint64_t upload_bytes=0,read_bytes=0,timed=0,time_errors=0,transient_decodes=0,transient_deferred=0;
        double gpu_ns=0;
        uint64_t desc_reuses=0,desc_misses=0,desc_writes=0,desc_us=0,upload_deferred=0,upload_combined=0,restore_deferred=0,restore_combined=0;
        uint64_t parked_reuses=0,parked_misses=0,parked_cpu_changes=0,restore_noops=0,parked_host_bytes=0;
        uint64_t deferred_copies=0,combined_copy_submits=0,mirror_builds=0,mirror_hits=0,guest_stores=0,index_lookups=0,index_candidates=0;
        std::array<uint64_t,size_t(VulkanCore::SubmitKind::Count)> kinds{};
        std::array<uint64_t,size_t(VulkanCore::ReadReason::Count)> read_reasons{},hit_reasons{};
        std::set<const VulkanDeviceContext*> devices;
        uint64_t version_groups=0,max_versions=0,extra_version_bytes=0,version_evictions=0,version_evicted_bytes=0,version_flushes=0,snapshot_bytes=0,packed_compares=0,shader_local_hits=0;
        auto collect=[&](const VulkanCore& c){
            snapshot_bytes+=c.cache_snapshot_bytes_avoided;packed_compares+=c.packed_color_compares;shader_local_hits+=c.shaders.LocalHits();
            version_evictions+=c.texture_version_evictions;version_evicted_bytes+=c.texture_version_evicted_bytes;version_flushes+=c.texture_version_prune_flushes;
            for(auto i=c.texture_index.begin();i!=c.texture_index.end();){
                const auto last=c.texture_index.upper_bound(i->first);uint64_t count=0,bytes=0,largest=0;
                for(;i!=last;++i){++count;bytes+=i->second->gpu_bytes;largest=std::max(largest,uint64_t(i->second->gpu_bytes));}
                if(count>1){++version_groups;extra_version_bytes+=bytes-largest;}
                max_versions=std::max(max_versions,count);
            }
            submits+=c.queue_submissions;batches+=c.draw_batches;reads+=c.readback_copies;depth_reads+=c.depth_readback_copies;
            decodes+=c.texture_decodes;tex_hits+=c.texture_cache_hits;raw_hits+=c.raw_texture_hits;evictions+=c.texture_cache_evictions;
            buffer_bytes+=c.buffer_bytes;image_bytes+=c.image_bytes;
            if(devices.insert(c.context.get()).second){reserved+=c.context->images.ReservedBytes();blocks+=c.context->images.BlockCount();}
            host_tex+=c.TextureHostCapacity();entries+=c.texture_cache.size();desc_copies+=c.descriptor_copies;desc_calls+=c.descriptor_copy_calls;
            gpu_copies+=c.gpu_color_copies;gpu_reuses+=c.gpu_color_reuses;gpu_bytes+=c.gpu_color_bytes;
            guest_mismatches+=c.gpu_color_guest_mismatches;mirror_bytes+=c.packed_guest_mirror.capacity();
            passes+=c.render_pass_begins;pass_reuses+=c.render_pass_reuses;binds+=c.pipeline_binds;fence_us+=c.us_fence_wait;
            viewport_skips+=c.viewport_skips;scissor_skips+=c.scissor_skips;blend_skips+=c.blend_constant_skips;
            upload_bytes+=c.cpu_to_gpu_bytes;read_bytes+=c.gpu_to_cpu_bytes;timed+=c.gpu_timed_submits;time_errors+=c.gpu_timestamp_errors;
            transient_decodes+=c.transient_texture_decodes;transient_deferred+=c.transient_deferred_uploads;gpu_ns+=c.gpu_execution_ns;
            parked_reuses+=c.aux_color_reuses;parked_misses+=c.aux_color_misses;parked_cpu_changes+=c.aux_color_cpu_changes;restore_noops+=c.restore_noops;
            parked_host_bytes+=c.parked_color.rgba.capacity()+c.aux_color_scratch.capacity();
            deferred_copies+=c.deferred_color_copies;combined_copy_submits+=c.combined_color_copy_submits;
            mirror_builds+=c.color_mirror_builds;mirror_hits+=c.color_mirror_hits;guest_stores+=c.guest_color_stores;
            index_lookups+=c.texture_index_lookups;index_candidates+=c.texture_index_candidates;
            desc_reuses+=c.descriptor_set_reuses;desc_misses+=c.descriptor_set_misses;desc_writes+=c.descriptor_base_writes;desc_us+=c.us_descriptor;
            upload_deferred+=c.deferred_texture_uploads;upload_combined+=c.combined_texture_submits;
            restore_deferred+=c.deferred_restores;restore_combined+=c.combined_restore_submits;
            for(size_t i=0;i<kinds.size();++i)kinds[i]+=c.submit_kinds[i];
            for(size_t i=0;i<read_reasons.size();++i){read_reasons[i]+=c.color_read_reasons[i];hit_reasons[i]+=c.color_hit_reasons[i];}
        };
        collect(core_);
        for(const auto& [extent,a]:aux_)if(a.core)collect(*a.core);
        char line[4096];
        std::snprintf(line,sizeof(line),
            " vk_submits=%llu batches=%llu shaders=%zu/%zu/%zu pipelines=%llu/%llu tex_decodes=%llu tex_cache=%llu/%llu raw_hits=%llu samplers=%llu/%llu"
            " t_submit_ms=%.1f t_decode_ms=%.1f t_shader_ms=%.1f t_pipeline_ms=%.1f aux_targets=%zu aux_entries=%llu"
            " batch_full=%llu query_flushes=%llu readbacks=%llu t_texcheck_ms=%.1f t_readback_ms=%.1f"
            " vk_buffer_mb=%.1f vk_image_mb=%.1f t_coredraw_ms=%.1f t_auxdraw_ms=%.1f t_auxsubmit_ms=%.1f"
            " vk_total_submits=%llu vk_total_batches=%llu vk_total_color_reads=%llu vk_total_depth_reads=%llu"
            " vk_total_tex_decodes=%llu vk_total_tex_hits=%llu vk_total_raw_hits=%llu vk_total_tex_evictions=%llu"
            " vk_total_buffer_mb=%.1f vk_total_image_req_mb=%.1f vk_total_image_reserved_mb=%.1f vk_total_image_blocks=%llu"
            " vk_total_texture_host_mb=%.1f vk_total_texture_entries=%llu vk_total_descriptor_copies=%llu vk_total_descriptor_copy_calls=%llu vk_devices=%zu vk_gpu_color_copies=%llu vk_gpu_color_reuses=%llu vk_gpu_color_bytes=%llu vk_gpu_color_guest_mismatches=%llu vk_color_mirror_bytes=%llu vk_total_render_passes=%llu vk_total_pass_reuses=%llu vk_total_pipeline_binds=%llu t_total_fence_wait_ms=%.1f"
            " vk_submit_batch=%llu vk_submit_color_read=%llu vk_submit_depth_read=%llu vk_submit_texture=%llu vk_submit_color_copy=%llu vk_submit_depth_copy=%llu vk_submit_restore=%llu vk_submit_init=%llu"
            " vk_cpu_to_gpu_bytes=%llu vk_gpu_to_cpu_bytes=%llu vk_transient_decodes=%llu vk_gpu_timed_submits=%llu vk_gpu_timestamp_errors=%llu t_gpu_execution_ms=%.3f"
            " vk_aux_color_reuses=%llu vk_aux_color_misses=%llu vk_aux_color_cpu_changes=%llu vk_restore_noops=%llu vk_parked_color_host_bytes=%llu vk_deferred_color_copies=%llu vk_combined_color_copy_submits=%llu vk_color_mirror_builds=%llu vk_color_mirror_hits=%llu vk_guest_color_stores=%llu vk_texture_index_lookups=%llu vk_texture_index_candidates=%llu vk_descriptor_set_reuses=%llu vk_descriptor_set_misses=%llu vk_descriptor_base_writes=%llu t_descriptor_ms=%.3f vk_deferred_texture_uploads=%llu vk_combined_texture_submits=%llu vk_deferred_restores=%llu vk_combined_restore_submits=%llu",
            (unsigned long long)core_.queue_submissions,(unsigned long long)core_.draw_batches,
            core_.shaders.Compiled(),core_.shaders.Hits(),core_.shaders.Evicted(),
            (unsigned long long)core_.pipeline_creates,(unsigned long long)core_.pipeline_hits,
            (unsigned long long)core_.texture_decodes,(unsigned long long)core_.texture_cache_hits,
            (unsigned long long)core_.texture_cache_evictions,(unsigned long long)core_.raw_texture_hits,
            (unsigned long long)core_.sampler_creates,(unsigned long long)core_.sampler_cache_hits,
            core_.us_submit/1000.0,core_.us_decode/1000.0,core_.us_shader/1000.0,core_.us_pipeline/1000.0,
            aux_.size(),(unsigned long long)aux_entries_,
            (unsigned long long)core_.batch_full,(unsigned long long)core_.query_flushes,(unsigned long long)core_.readback_copies,
            core_.us_texture_check/1000.0,core_.us_readback/1000.0,
            core_.buffer_bytes/1048576.0,core_.image_bytes/1048576.0,core_.us_draw/1000.0,
            aux_draw_us/1000.0,aux_submit_us/1000.0,
            (unsigned long long)submits,(unsigned long long)batches,(unsigned long long)reads,(unsigned long long)depth_reads,
            (unsigned long long)decodes,(unsigned long long)tex_hits,(unsigned long long)raw_hits,(unsigned long long)evictions,
            buffer_bytes/1048576.0,image_bytes/1048576.0,reserved/1048576.0,(unsigned long long)blocks,
            host_tex/1048576.0,(unsigned long long)entries,(unsigned long long)desc_copies,(unsigned long long)desc_calls,devices.size(),(unsigned long long)gpu_copies,(unsigned long long)gpu_reuses,
             (unsigned long long)gpu_bytes,(unsigned long long)guest_mismatches,(unsigned long long)mirror_bytes,
             (unsigned long long)passes,(unsigned long long)pass_reuses,(unsigned long long)binds,fence_us/1000.0,
             (unsigned long long)kinds[0],(unsigned long long)kinds[1],(unsigned long long)kinds[2],(unsigned long long)kinds[3],
             (unsigned long long)kinds[4],(unsigned long long)kinds[5],(unsigned long long)kinds[6],(unsigned long long)kinds[7],
             (unsigned long long)upload_bytes,(unsigned long long)read_bytes,(unsigned long long)transient_decodes,
             (unsigned long long)timed,(unsigned long long)time_errors,timed?gpu_ns/1000000.0:-1.0,
             (unsigned long long)parked_reuses,(unsigned long long)parked_misses,(unsigned long long)parked_cpu_changes,
             (unsigned long long)restore_noops,(unsigned long long)parked_host_bytes,
             (unsigned long long)deferred_copies,(unsigned long long)combined_copy_submits,
             (unsigned long long)mirror_builds,(unsigned long long)mirror_hits,(unsigned long long)guest_stores,
             (unsigned long long)index_lookups,(unsigned long long)index_candidates,
             (unsigned long long)desc_reuses,(unsigned long long)desc_misses,(unsigned long long)desc_writes,desc_us/1000.0,(unsigned long long)upload_deferred,(unsigned long long)upload_combined,
             (unsigned long long)restore_deferred,(unsigned long long)restore_combined);
        std::string result=line;
        uint64_t live=0,free=0,largest=0,freed=0,released=0,ranges=0,allocs=0,frees=0,reuses=0,new_blocks=0,released_blocks=0;
        for(const auto* device:devices){auto s=device->images.Telemetry();live+=s.live;free+=s.free;largest=std::max(largest,uint64_t(s.largest));freed+=s.freed;released+=s.released;ranges+=s.ranges;allocs+=s.allocations;frees+=s.frees;reuses+=s.reuses;new_blocks+=s.new_blocks;released_blocks+=s.released_blocks;}
        auto add=[&](const char* key,uint64_t value){result+=' ';result+=key;result+='=';result+=std::to_string(value);};
        add("vk_transient_deferred_uploads",transient_deferred);
        add("vk_shader_local_hits",shader_local_hits);
        if(core_.context){
            add("vk_shader_disk_loaded",core_.context->shader_store.Loaded());add("vk_shader_disk_hits",core_.context->shader_store.Hits());
            add("vk_shader_disk_added",core_.context->shader_store.Added());add("vk_cache_checkpoints",core_.context->cache_checkpoints);
        }
        add("vk_main_draw_batch_limit",core_.draw_batch_limit);
        add("vk_main_peak_pending_draws",core_.peak_pending_draws);
        add("vk_main_extended_draws",core_.extended_draws);
        add("vk_main_extended_geometry_capacity",core_.extended_geometry_capacity);
        add("vk_main_extended_budget_flushes",core_.extended_budget_flushes);
        uint64_t host_read_cached=core_.host_read_buffers_cached,host_read_uncached=core_.host_read_buffers_uncached;
        for(const auto& [extent,a]:aux_)if(a.core){host_read_cached+=a.core->host_read_buffers_cached;host_read_uncached+=a.core->host_read_buffers_uncached;}
        add("vk_readback_buffers_cached",host_read_cached);add("vk_readback_buffers_uncached",host_read_uncached);
        add("vk_cache_snapshot_bytes_avoided",snapshot_bytes);add("vk_packed_color_compares",packed_compares);
        add("vk_viewport_skips",viewport_skips);add("vk_scissor_skips",scissor_skips);add("vk_blend_constant_skips",blend_skips);
        add("vk_copy_full_overwrites",full_copy_overwrites_);add("vk_copy_readbacks_avoided",full_copy_readbacks_avoided_);
        add("vk_copy_readback_bytes_avoided",full_copy_readback_bytes_avoided_);add("vk_copy_bulk_regions",bulk_color_copies_);
        add("vk_texture_version_groups",version_groups);add("vk_texture_max_versions",max_versions);add("vk_texture_extra_version_bytes",extra_version_bytes);
        add("vk_texture_version_evictions",version_evictions);add("vk_texture_version_evicted_bytes",version_evicted_bytes);add("vk_texture_version_prune_flushes",version_flushes);
        add("vk_image_live_bytes",live);add("vk_image_free_bytes",free);add("vk_image_largest_free_bytes",largest);add("vk_image_freed_bytes",freed);add("vk_image_released_bytes",released);add("vk_image_free_ranges",ranges);add("vk_image_allocations",allocs);add("vk_image_frees",frees);add("vk_image_pool_reuses",reuses);add("vk_image_blocks_created",new_blocks);add("vk_image_blocks_released",released_blocks);
        constexpr const char* names[]={"other","aux_guest","aux_entry","target_switch","copyrects","present","sync"};
        static_assert(std::size(names)==size_t(VulkanCore::ReadReason::Count));
        for(size_t i=0;i<read_reasons.size();++i){
            result+=" vk_read_";result+=names[i];result+='=';result+=std::to_string(read_reasons[i]);
            result+=" vk_read_hit_";result+=names[i];result+='=';result+=std::to_string(hit_reasons[i]);
        }
        #ifdef __ANDROID__
        if(window_presenter_)result+=window_presenter_->Counters();
        #endif
        return result;
    }
#ifdef __ANDROID__
    bool PresentWindow(ANativeWindow* window,uint64_t generation){
        if(!shared_device_||!core_.context||!core_.context->window_swapchain)return false;
        if(!window_presenter_)window_presenter_=std::make_unique<AndroidSwapchain>(*core_.context);
        return window_presenter_->Present(window,generation,core_);
    }
#endif
    // Cumulative shader compiles, pipeline creations and texture decodes
    // over all cores (slow-frame attribution; cheap, read once per present).
    std::array<uint64_t,3> WorkCounters()const{
        std::array<uint64_t,3> w{core_.shaders.Compiled(),core_.pipeline_creates,core_.texture_decodes};
        for(const auto& [extent,a]:aux_)if(a.core){w[0]+=a.core->shaders.Compiled();w[1]+=a.core->pipeline_creates;w[2]+=a.core->texture_decodes;}
        return w;
    }
    std::array<uint8_t,4> ReadPixel(uint32_t x,uint32_t y){if(!core_.frame_valid||x>=core_.W||y>=core_.H)throw std::out_of_range("Invalid Vulkan pixel read");return core_.Pixel(x,y);}
    void ReadbackColor(const gpu::Surface& s){Target(s);Writeback(VulkanCore::ReadReason::Present);}
    void BeginRotatedFrame(const gpu::Surface& s){
        if(!target_.header||target_.header!=s.header||!core_.frame_valid)throw std::logic_error("Invalid Vulkan rotation");
        core_.FlushBatch();
        auto old=address_;target_={};Target(s);
        if(old==address_)throw std::logic_error("Vulkan rotation did not change backing");
        core_.frame_valid=false;core_.readback_valid=false;rotated_=true;
        // Retain the selected depth/stencil image across color swaps.
    }
    void RestoreRotatedColor(const gpu::Surface& s){
        Target(s);EnsureColor();
    }
    void Present(const gpu::Surface& front)override{
        VerifyAllDepthMirrors();ReadbackColor(front);
        core_.PruneTextureVersions();
        for(auto& [extent,a]:aux_)if(a.core)a.core->PruneTextureVersions();
        ++presented_frames_;
        if(core_.context)core_.context->Checkpoint(presented_frames_);
    }
    void Sync(uint32_t data,uint32_t size)override{
        if(!size)return;
        if(active_aux_&&Overlap(data,size,active_aux_->address,uint64_t(active_aux_->pitch)*active_aux_->core->H))SettleAux();
        for(unsigned slot=0;slot<depth_backings_.size();++slot){
            const auto& e=depth_backings_[slot];
            if(!e.header||!Overlap(data,size,e.address,uint64_t(e.pitch)*core_.H))continue;
            if(data<e.address||uint64_t(data)+size>uint64_t(e.address)+uint64_t(e.pitch)*core_.H)
                throw std::logic_error("Vulkan partial depth resource overlap");
            ReadbackDepth(slot);return;
        }
        if(target_.header&&uint64_t(data)<uint64_t(address_)+uint64_t(pitch_)*core_.H&&uint64_t(address_)<uint64_t(data)+size)Writeback(VulkanCore::ReadReason::Sync);
    }
    void SyncLate(uint32_t data)override{Sync(data,1);}
    void Flush()override{core_.FlushBatch();if(active_aux_)active_aux_->core->FlushBatch();}
    uint32_t Fence()override{Flush();return gpu::Backend::Fence();}
    void WaitFence(uint32_t)override{Flush();}
    void WaitResource(uint32_t)override{Flush();}
    void WaitGpuFrame(uint64_t)override{Flush();}
    void SetGamma(const uint8_t*)override{throw std::logic_error("Vulkan gamma not integrated");}
    void ClearReport()override{
        if(!core_.visibility_query)throw std::logic_error("Precise Vulkan visibility query unavailable");
        SettleAux();
        core_.FlushBatch();core_.visible_pixels=0;
    }
    void GetReport(uint32_t address)override{
        if(!core_.visibility_query)throw std::logic_error("Precise Vulkan visibility query unavailable");
        if(address%16||address<0x80000000u||address>=0x81000000u||
           DepthOverlap(address,16)||(target_.header&&Overlap(address,16,address_,uint64_t(pitch_)*core_.H)))
            throw std::logic_error("Invalid Vulkan visibility report address");
        for(const auto& color:saved_)if(color.pitch&&Overlap(address,16,color.address,uint64_t(color.pitch)*core_.H))
            throw std::logic_error("Vulkan visibility report aliases saved color");
        auto* out=gpu::CheckedGuestRange(address,16);
        core_.FlushBatch();
        // Pinned XboxXBERecomp D3D12 DeliverReports uses the presented
        // frame epoch in the time field, not an emulated NV2A clock.
        uint32_t words[3]={presented_frames_,0,core_.visible_pixels};
        std::memcpy(out,words,sizeof(words));
        std::atomic_thread_fence(std::memory_order_release);
        const uint32_t done=0;std::memcpy(out+12,&done,4);
    }
};
}
