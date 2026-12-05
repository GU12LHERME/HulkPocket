#include "vulkan_bridge_backend.h"
#include "wsi_selection.h"
#include "presentation_composer.h"
#include "../xbe_d3d8_bridge.h"
using namespace hulkpocket::vkexp;
namespace {
constexpr uint32_t W=64,H=64;
using Fixture=VulkanCore;
void Expect(const char* label,std::array<uint8_t,4> got,std::array<int,4> want){
    std::printf("%s: RGBA %u %u %u %u\n",label,got[0],got[1],got[2],got[3]);
    for(unsigned i=0;i<4;++i)if(std::abs(int(got[i])-want[i])>1)throw std::runtime_error(std::string(label)+" pixel mismatch");
}
}
int main(int argc,char** argv){
    if(argc!=2)return 2;
    try{
        {
            VkSurfaceCapabilitiesKHR caps{};caps.supportedTransforms=VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR;caps.currentTransform=VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR;
            if(ChooseSurfaceTransform(caps)!=caps.currentTransform||!QuarterTurn(caps.currentTransform))throw std::runtime_error("WSI rotation selection");
            caps.supportedTransforms|=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
            if(ChooseSurfaceTransform(caps)!=caps.currentTransform)throw std::runtime_error("WSI current transform must win over identity");
            caps.currentExtent={1920,1080};caps.minImageExtent={1,1};caps.maxImageExtent={4096,4096};
            caps.supportedCompositeAlpha=VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;caps.supportedUsageFlags=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            const auto extent=ChooseSurfaceExtent(caps,caps.currentTransform,1920,1080);
            if(extent.width!=1080||extent.height!=1920)throw std::runtime_error("WSI pre-rotated extent");
            const auto transform=caps.currentTransform;
            if(SurfaceConfigurationChanged(caps,transform,extent,VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,1920,1080))throw std::runtime_error("WSI unchanged surface");
            caps.currentExtent={1600,900};
            if(!SurfaceConfigurationChanged(caps,transform,extent,VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,1600,900))throw std::runtime_error("WSI resized surface");
            caps.currentExtent={1920,1080};caps.currentTransform=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
            if(!SurfaceConfigurationChanged(caps,transform,extent,VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,1920,1080))throw std::runtime_error("WSI rotated surface");
            WsiRecoveryBudget budget{};
            for(unsigned i=0;i<4;++i){if(!budget.TryRebuild())throw std::runtime_error("WSI recovery denied early");budget.Presented();}
            if(budget.TryRebuild())throw std::runtime_error("WSI unbounded recovery");
            for(unsigned i=0;i<60;++i)budget.Presented();
            if(!budget.TryRebuild())throw std::runtime_error("WSI recovery not renewed");
            auto alpha=ChooseCompositeAlpha(VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR);
            if(alpha!=VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR||!RequiresComposition(VK_IMAGE_USAGE_TRANSFER_DST_BIT,alpha,VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)||!RequiresComposition(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR))throw std::runtime_error("WSI composition selection");
        }
        {
            VkPhysicalDeviceProperties props{};props.vendorID=1;props.deviceID=2;props.pipelineCacheUUID[0]=42;
            std::vector<uint8_t> data(32);uint32_t header[]={32,VK_PIPELINE_CACHE_HEADER_VERSION_ONE,1,2};
            std::memcpy(data.data(),header,sizeof(header));std::memcpy(data.data()+16,props.pipelineCacheUUID,VK_UUID_SIZE);
            if(!ValidPipelineCache(data,props))throw std::runtime_error("Valid pipeline cache rejected");
            data[16]^=1;if(ValidPipelineCache(data,props))throw std::runtime_error("Wrong pipeline UUID accepted");
            data[16]^=1;data[0]=64;if(ValidPipelineCache(data,props))throw std::runtime_error("Truncated pipeline header accepted");
            data[0]=32;data.resize(31);if(ValidPipelineCache(data,props))throw std::runtime_error("Short pipeline cache accepted");
            data.resize(64);
            auto path=std::filesystem::current_path()/("hulk-pipeline-regression-"+std::to_string(getpid()));
            struct Cleanup {std::filesystem::path path;~Cleanup(){std::error_code ec;std::filesystem::remove(path,ec);}} cleanup{path};
            if(!WritePipelineCache(path.string(),data)||ReadPipelineCache(path.string(),props)!=data)
                throw std::runtime_error("Pipeline cache disk roundtrip failed");
            {std::fstream file(path,std::ios::binary|std::ios::in|std::ios::out);file.seekp(-1,std::ios::end);file.put(char(1));}
            if(!ReadPipelineCache(path.string(),props).empty())throw std::runtime_error("Corrupted opaque pipeline cache accepted");
        }
        // Persistent runtime SPIR-V: exact roundtrip, foreign/corrupt/truncated
        // files rejected whole, and a reloaded store replaces glslang compiles.
        {
            using Store=ShaderDiskStore;
            auto path=std::filesystem::current_path()/("hulk-shader-regression-"+std::to_string(getpid()));
            struct Cleanup {std::filesystem::path path;~Cleanup(){std::error_code ec;std::filesystem::remove(path,ec);}} cleanup{path};
            std::map<std::string,Store::Code> entries{{"k",std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{0x07230203u,1,2,3,4})}};
            auto bytes=Store::Serialize("id",entries);std::map<std::string,Store::Code> out;
            if(!Store::Parse(bytes,"id",out)||out.size()!=1||*out.at("k")!=*entries.at("k"))throw std::runtime_error("Shader store roundtrip");
            if(Store::Parse(bytes,"other",out)||!out.empty())throw std::runtime_error("Foreign shader store accepted");
            auto bad=bytes;bad.back()^=1;if(Store::Parse(bad,"id",out))throw std::runtime_error("Corrupt shader store accepted");
            bad=bytes;bad.resize(bad.size()-4);if(Store::Parse(bad,"id",out))throw std::runtime_error("Truncated shader store accepted");
            std::map<std::string,Store::Code> not_spirv{{"k",std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{1,2,3,4,5})}};
            if(Store::Parse(Store::Serialize("id",not_spirv),"id",out))throw std::runtime_error("Non-SPIR-V shader store accepted");
            Store first_store;first_store.Configure(path.string(),"id");
            if(std::strcmp(first_store.State(),"missing"))throw std::runtime_error("Missing shader store state");
            gpu::State state{};gpu::TexInfo tex[4]{};
            RuntimeShader compiled;
            {
                RuntimeShaders shaders;shaders.AttachDisk(&first_store);
                compiled=shaders.Pixel(state,tex);
                if(shaders.Compiled()!=1||shaders.DiskHits()||first_store.Added()!=1||!first_store.Dirty())throw std::runtime_error("Shader store not filled by compile");
            }
            if(!WriteFileAtomic(path.string(),first_store.TakeSnapshot())||first_store.Dirty())throw std::runtime_error("Shader store write");
            Store second_store;second_store.Configure(path.string(),"id");
            if(std::strcmp(second_store.State(),"loaded")||second_store.Loaded()!=1)throw std::runtime_error("Shader store reload");
            {
                RuntimeShaders shaders;shaders.AttachDisk(&second_store);
                auto reused=shaders.Pixel(state,tex);
                if(shaders.Compiled()||shaders.DiskHits()!=1||*reused.code!=*compiled.code||second_store.Dirty())throw std::runtime_error("Shader store hit did not replace compile");
            }
            Store other_install;other_install.Configure(path.string(),"id-reinstalled");
            if(std::strcmp(other_install.State(),"rejected")||other_install.Loaded())throw std::runtime_error("Shader store from another install accepted");
            Store disabled;disabled.Configure(path.string(),"");disabled.Add("k",entries.at("k"));
            if(disabled.Enabled()||disabled.Dirty())throw std::runtime_error("Shader store without identity enabled");
        }
        // Quiet-period checkpoint writes both caches without a clean exit.
        {
            auto dir=std::filesystem::current_path()/("hulk-cache-checkpoint-"+std::to_string(getpid()));
            std::filesystem::create_directories(dir);
            struct Cleanup {std::filesystem::path path;~Cleanup(){std::error_code ec;std::filesystem::remove_all(path,ec);
                unsetenv("HULK_PIPELINE_CACHE");unsetenv("HULK_SHADER_CACHE");unsetenv("HULK_SHADER_CACHE_ID");}} cleanup{dir};
            setenv("HULK_PIPELINE_CACHE",(dir/"pipe").c_str(),1);setenv("HULK_SHADER_CACHE",(dir/"spv").c_str(),1);setenv("HULK_SHADER_CACHE_ID","checkpoint",1);
            auto ctx=std::make_shared<VulkanDeviceContext>();ctx->Init();
            ctx->shader_store.Add("key",std::make_shared<const std::vector<uint32_t>>(std::vector<uint32_t>{0x07230203u,1,2,3,4}));
            // A real pipeline: drivers may return a header-only cache otherwise.
            Fixture drawn;drawn.Init(4,4,ctx);drawn.Draw(argv[1],false,false,false);drawn.ColorPixels();
            if(drawn.pipeline_creates!=1)throw std::runtime_error("Checkpoint fixture created no pipeline");
            ctx->Checkpoint(10);ctx->Checkpoint(10+VulkanDeviceContext::CheckpointQuietFrames-1);ctx->cache_writer.Join();
            if(ctx->cache_checkpoints||std::filesystem::exists(dir/"spv"))throw std::runtime_error("Checkpoint before quiet period");
            ctx->Checkpoint(10+VulkanDeviceContext::CheckpointQuietFrames);ctx->cache_writer.Join();
            if(ctx->cache_checkpoints!=1||ReadPipelineCache(ctx->pipeline_cache_path,ctx->cache_properties).empty()){
                size_t raw=0;vkGetPipelineCacheData(ctx->dev,ctx->pipeline_cache,&raw,nullptr);
                std::vector<uint8_t> head(raw);if(raw)vkGetPipelineCacheData(ctx->dev,ctx->pipeline_cache,&raw,head.data());
                uint32_t w[4]{};std::memcpy(w,head.data(),std::min<size_t>(raw,16));
                throw std::runtime_error("Pipeline checkpoint not written: checkpoints="+std::to_string(ctx->cache_checkpoints)+
                    " raw="+std::to_string(raw)+" header="+std::to_string(w[0])+","+std::to_string(w[1])+","+std::to_string(w[2])+","+std::to_string(w[3])+
                    " props="+std::to_string(ctx->cache_properties.vendorID)+","+std::to_string(ctx->cache_properties.deviceID)+
                    " uuid_match="+std::to_string(raw>=32&&!std::memcmp(head.data()+16,ctx->cache_properties.pipelineCacheUUID,16))+
                    " file="+std::to_string(std::filesystem::exists(ctx->pipeline_cache_path)));
            }
            ShaderDiskStore reread;reread.Configure((dir/"spv").string(),"checkpoint");
            if(reread.Loaded()!=1)throw std::runtime_error("Shader checkpoint not written");
            ctx->Checkpoint(1000);ctx->cache_writer.Join();
            if(ctx->cache_checkpoints!=1)throw std::runtime_error("Checkpoint repeated without new work");
        }
        // Execute the same composition pipeline used by WSI, on an ordinary
        // image. Distinct source corners and nonopaque guest alpha expose
        // orientation, channel, alpha and layout errors; no actual WSI claim.
        {
            auto ctx=std::make_shared<VulkanDeviceContext>();ctx->Init();ctx->window_swapchain=true;
            Fixture source;source.Init(2,2,ctx);
            const uint32_t pixels[]={0x00112233,0x40445566,0x80778899,0xffaabbcc};
            source.RestoreColor(reinterpret_cast<const uint8_t*>(pixels),8);
            (void)source.ColorPixels();
            Image output{};Buffer capture{};
            source.CreateImage(output,2,2,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            source.CreateBuffer(capture,16,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
            const unsigned order[4][4]={{0,1,2,3},{2,0,3,1},{3,2,1,0},{1,3,0,2}};
            const VkSurfaceTransformFlagBitsKHR rotations[]={VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR,VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR,VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR};
            for(unsigned i=0;i<4;++i){
                PresentationComposer compose(*ctx,{2,2},Format,rotations[i],{output.image});
                compose.Init(source,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                source.Begin();compose.Record(source.cmd,source,0);
                VkBufferImageCopy region{};region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};region.imageExtent={2,2,1};
                vkCmdCopyImageToBuffer(source.cmd,output.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,capture.b,1,&region);
                source.Submit();
                const auto* bytes=static_cast<const uint8_t*>(capture.data);
                for(unsigned n=0;n<4;++n){const auto want=pixels[order[i][n]];Expect("composition rotation and opaque alpha",{bytes[4*n],bytes[4*n+1],bytes[4*n+2],bytes[4*n+3]},{int((want>>16)&255),int((want>>8)&255),int(want&255),255});}
            }
            source.Destroy(capture);source.Destroy(output);
            Expect("composition preserves source",source.Pixel(0,0),{17,34,51,0});
        }
        // The device context must survive either core and share memory blocks.
        {
            auto main=std::make_unique<Fixture>();main->Init();
            Fixture aux;aux.Init(32,32,main->context);
            if(main->dev!=aux.dev||main->queue!=aux.queue||main->pipeline_cache!=aux.pipeline_cache||
               main->context.get()!=aux.context.get())throw std::runtime_error("Auxiliary context not shared");
            auto& allocator=main->context->images;
            auto before=allocator.Telemetry();
            Image a{},b{};
            main->CreateImage(a,64,64,VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT);
            main->CreateImage(b,128,64,VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT);
            auto during=allocator.Telemetry();
            if(during.live!=before.live+a.bytes+b.bytes||during.live+during.free!=allocator.ReservedBytes())
                throw std::runtime_error("Image pool accounting mismatch");
            main->Destroy(a);main->Destroy(b);
            auto after=allocator.Telemetry();
            if(after.live!=before.live||after.live+after.free!=allocator.ReservedBytes()||after.frees!=before.frees+2)
                throw std::runtime_error("Image pool release accounting mismatch");
            main->ClearFrame(0xf3,0xff123456,1,0);
            aux.ClearFrame(0xf3,0xffabcdef,1,0);
            Expect("shared main independent color",main->Pixel(0,0),{18,52,86,255});
            Expect("shared aux independent color",aux.Pixel(0,0),{171,205,239,255});
            main->SnapshotColorTextureFrom(aux,0);
            auto submits=main->queue_submissions;
            main->SnapshotColorTextureFrom(aux,0);
            if(main->queue_submissions!=submits||main->gpu_color_reuses!=1)throw std::runtime_error("Unchanged GPU snapshot not reused");
            aux.ClearFrame(0xf0,0xff123456,1,0);
            main->SnapshotColorTextureFrom(aux,0);
            if(main->gpu_color_copies!=2||main->queue_submissions<=submits)throw std::runtime_error("New source generation not copied");
            main.reset();
            aux.ClearFrame(0xf0,0xff654321,1,0);
            Expect("shared context survives main destruction",aux.Pixel(0,0),{101,67,33,255});
        }
        {
            Fixture f;f.Init(32,32);
            std::vector<uint32_t> a(32*33,0xff123456),b(32*33,0xffabcdef);
            auto bytes=[](const auto& x){return reinterpret_cast<const uint8_t*>(x.data());};
            auto submits=f.queue_submissions;
            f.RestoreColor(bytes(a),33*4);
            if(f.queue_submissions!=submits+1)throw std::runtime_error("Restore split clear and upload");
            Expect("auxiliary first restore",f.Pixel(0,0),{18,52,86,255});
            const auto* mirror=f.PackedColorMirror();
            if(mirror[0]!=0x56||mirror[1]!=0x34||mirror[2]!=0x12||mirror[3]!=0xff||f.PackedColorMirror()!=mirror||f.color_mirror_builds!=1||f.color_mirror_hits!=1)
                throw std::runtime_error("Packed mirror conversion or reuse failed");
            std::vector<uint8_t> original(37*4),swapped(37*4),roundtrip(37*4);
            for(size_t i=0;i<original.size();++i)original[i]=uint8_t(i*13+7);
            SwapColorChannels(swapped.data(),original.data(),37);SwapColorChannels(roundtrip.data(),swapped.data(),37);
            if(roundtrip!=original||swapped[0]!=original[2]||swapped[3]!=original[3])throw std::runtime_error("Color conversion tail mismatch");
            for(size_t n=0;n<=37;++n){
                if(!SameSwappedColorRow(swapped.data(),original.data(),n))throw std::runtime_error("Exact color comparison failed");
                for(size_t b=0;b<n*4;++b){
                    swapped[b]^=1;
                    if(SameSwappedColorRow(swapped.data(),original.data(),n))throw std::runtime_error("Color mutation not detected");
                    swapped[b]^=1;
                }
            }
            submits=f.queue_submissions;f.ReplaceColor(bytes(a),33*4);
            if(f.queue_submissions!=submits||f.restore_noops!=1||f.packed_color_compares!=1)throw std::runtime_error("Exact restore submitted or packed mirror not reused");
            f.SwitchAuxColor(1,33*4,2,33*4,bytes(b));
            if(f.frame_valid)throw std::runtime_error("Unknown backing marked valid");
            f.RestoreColor(bytes(b),33*4);
            Expect("auxiliary second restore",f.Pixel(0,0),{171,205,239,255});
            submits=f.queue_submissions;
            a[32]=0; // padding must not invalidate the visible image
            f.SwitchAuxColor(2,33*4,1,33*4,bytes(a));
            if(!f.frame_valid||f.queue_submissions!=submits||f.aux_color_reuses!=1)throw std::runtime_error("Parked backing not reused");
            Expect("parked auxiliary first color",f.Pixel(0,0),{18,52,86,255});
            b[0]=0xffa04020;
            f.SwitchAuxColor(1,33*4,2,33*4,bytes(b));
            if(f.frame_valid||f.aux_color_cpu_changes!=1)throw std::runtime_error("Parked CPU write ignored");
            f.RestoreColor(bytes(b),33*4);
            Expect("parked CPU write restored",f.Pixel(0,0),{160,64,32,255});
            b[0]=0xff010203;f.VerifyAuxColor(bytes(b),33*4);
            if(f.frame_valid||f.aux_color_cpu_changes!=2)throw std::runtime_error("Re-entry CPU write ignored");
            f.RestoreColor(bytes(b),33*4);
            Expect("re-entry CPU write restored",f.Pixel(0,0),{1,2,3,255});
            f.VerifyAuxColor(bytes(a),33*4); // new guest content
            submits=f.queue_submissions;
            f.RestoreColor(bytes(a),33*4,true);
            if(!f.pending_restore||f.queue_submissions!=submits)
                throw std::runtime_error("Auxiliary restore submitted early");
            f.Draw(argv[1],false,false,false,false,nullptr,false,nullptr,false,true);
            Expect("deferred restore preserves outside triangle",f.Pixel(0,0),{18,52,86,255});
            if(f.queue_submissions!=submits+1||f.pending_restore||!f.combined_restore_submits)
                throw std::runtime_error("Auxiliary restore not combined with draw");
            f.SnapshotColorTexture(0);f.FlushBatch(); // allocate the sampled image once
            submits=f.queue_submissions;const auto revisions=f.descriptor_revisions[2];
            f.ClearFrame(0xf0,0xffabcdef,1,0);
            f.SnapshotColorTexture(0);
            if(f.queue_submissions!=submits||f.pending_color_copies!=1||f.descriptor_revisions[2]!=revisions)
                throw std::runtime_error("Same-view snapshot forced submit or descriptor rewrite");
            f.Draw(argv[1],false,true,false,false,nullptr,false,nullptr,false,true);
            f.FlushBatch();
            if(f.queue_submissions!=submits+1||!f.combined_color_copy_submits)throw std::runtime_error("Snapshot not batched with draw");
        }
        { Fixture f;f.Init(64,64,{},VulkanCore::MaxBatchLimit);
        f.Draw(argv[1],false,false,false);Expect("diffuse center",f.Pixel(32,32),{0,255,0,255});Expect("outside triangle",f.Pixel(0,0),{0,0,0,255});
        f.Draw(argv[1],false,false,true);Expect("alpha blend",f.Pixel(32,32),{128,0,127,191});
        f.Draw(argv[1],true,true,false);Expect("packed directional modulate",f.Pixel(32,32),{0,0,64,255});
        f.Draw(argv[1],false,true,false,true);Expect("two-stage indexed modulation",f.Pixel(32,32),{64,255,16,255});
        using namespace gpu;
        State constant_blend{};constant_blend.simple[kMColorWriteEnable/4]=0x01010101;
        constant_blend.simple[kMBlendEnable/4]=1;
        constant_blend.simple[kMSrcBlend/4]=0x8001;constant_blend.simple[kMDestBlend/4]=0;
        constant_blend.simple[kMBlendOp/4]=0x8006;
        constant_blend.simple[kMBlendColor/4]=0x804080c0;
        f.Draw(argv[1],false,false,true,false,&constant_blend);
        Expect("Xbox constant color blend",f.Pixel(32,32),{64,0,0,64});
        auto blend_pipelines=f.pipeline_creates;
        constant_blend.simple[kMBlendColor/4]=0x40c08040;
        f.Draw(argv[1],false,false,true,false,&constant_blend);
        Expect("Xbox changed blend constant",f.Pixel(32,32),{192,0,0,32});
        if(f.pipeline_creates!=blend_pipelines)throw std::runtime_error("Blend constant recreated pipeline");
        constant_blend.simple[kMSrcBlend/4]=0x308;
        if(TranslateRaster(constant_blend).color.srcAlphaBlendFactor!=VK_BLEND_FACTOR_ONE)
            throw std::runtime_error("Xbox saturation alpha mapping");
        State state{};state.simple[kMColorWriteEnable/4]=0x01010101;
        f.Draw(argv[1],false,false,false,false,&state,true);Expect("overdraw control",f.Pixel(32,32),{255,0,0,255});
        state.rs[kRsZEnable]=1;state.simple[kMZWriteEnable/4]=1;state.simple[kMZFunc/4]=0x201;
        f.Draw(argv[1],false,false,false,false,&state,true);Expect("Xbox depth occlusion",f.Pixel(32,32),{0,255,0,255});
        state.simple[kMZWriteEnable/4]=0;
        f.Draw(argv[1],false,false,false,false,&state,true);Expect("Xbox depth write disabled",f.Pixel(32,32),{255,0,0,255});
        state.rs[kRsZEnable]=0;state.rs[kRsStencilEnable]=1;state.rs[kRsStencilFail]=0x1e00;
        state.simple[kMStencilFunc/4]=0x202;state.simple[kMStencilMask/4]=255;state.simple[kMStencilWriteMask/4]=255;
        state.simple[kMStencilPass/4]=0x1e02;state.simple[kMStencilZFail/4]=0x1e00;
        f.Draw(argv[1],false,false,false,false,&state,true);Expect("Xbox stencil increment and reject",f.Pixel(32,32),{0,255,0,255});
        state.simple[kMStencilWriteMask/4]=0;
        f.Draw(argv[1],false,false,false,false,&state,true);Expect("Xbox stencil write mask",f.Pixel(32,32),{255,0,0,255});
        state.rs[kRsStencilEnable]=0;state.simple[kMColorWriteEnable/4]=0x10000;
        f.Draw(argv[1],false,false,false,false,&state);Expect("Xbox color write mask",f.Pixel(32,32),{0,0,0,255});
        state.rs[kRsZEnable]=2;bool rejected=false;
        try{(void)hulkpocket::vkexp::TranslateRaster(state);}catch(const std::invalid_argument&){rejected=true;}
        if(!rejected)throw std::runtime_error("Unsupported W-buffer silently accepted");
        state.rs[kRsZEnable]=0;state.simple[kMColorWriteEnable/4]=0x01010101;
        state.rs[kRsCullMode]=0x900;f.Draw(argv[1],false,false,false,false,&state);
        auto cw=f.Pixel(32,32);
        state.rs[kRsCullMode]=0x901;f.Draw(argv[1],false,false,false,false,&state);
        auto ccw=f.Pixel(32,32);
        const std::array<uint8_t,4> drawn{0,255,0,255},culled{0,0,0,255};
        if(!((cw==drawn&&ccw==culled)||(cw==culled&&ccw==drawn)))
            throw std::runtime_error("Opposite Xbox windings did not cull complementary faces");
        state.rs[kRsCullMode]=0;
        // Equal-depth overlay is rejected by LESS until a negative Xbox
        // polygon offset moves it slightly toward the camera.
        State bias{};bias.rs[kRsZEnable]=1;
        bias.simple[kMColorWriteEnable/4]=0x01010101;
        bias.simple[kMZWriteEnable/4]=1;bias.simple[kMZFunc/4]=0x201;
        f.Draw(argv[1],false,false,false,false,&bias);
        f.Draw(argv[1],false,false,true,false,&bias,false,nullptr,false,true);
        Expect("equal depth overlay rejected",f.Pixel(32,32),{0,255,0,255});
        bias.simple[kMSolidOffsetEnable/4]=1;
        bias.simple[kMDepthOffset/4]=std::bit_cast<uint32_t>(-1024.f);
        if(f.depth_format==VK_FORMAT_D24_UNORM_S8_UINT){
            f.Draw(argv[1],false,false,true,false,&bias,false,nullptr,false,true);
            Expect("negative polygon offset draws overlay",f.Pixel(32,32),{255,0,0,128});
        }else{
            bool unsupported=false;
            try{(void)TranslateWinding(bias,true,f.depth_format);}catch(const std::invalid_argument&){unsupported=true;}
            if(!unsupported)throw std::runtime_error("Floating-point constant depth bias silently accepted");
        }
        // End-to-end synthetic Xbox resource headers and committed memory.
        hulkpocket::XboxGuestAddressSpace memory;
        memory.Commit(0x10000,0x10000);memory.Commit(0x80100000,0x10000);
        ScopedGuestMemory scope(memory);
        constexpr uint32_t tex=0x10000,vb=0x10100,ix=0x10200,rt=0x10300;
        {
            // Compare the fused linear conversion with the generic decoder
            // on pitched rows, varied alpha and a non-vector-aligned width.
            constexpr uint32_t linear=0x10400,width=37,height=3,pitch=192;
            memory.Write32(linear,0x50000);memory.Write32(linear+4,0x105000);
            memory.Write32(linear+12,0x00011221);
            memory.Write32(linear+16,(width-1)|((height-1)<<12)|((pitch/64-1)<<24));
            std::vector<uint8_t> source(pitch*height);
            for(size_t i=0;i<source.size();++i)source[i]=uint8_t(i*13+7);
            memory.Write(0x80105000,source.data(),source.size());
            TextureDesc desc{};
            if(!Describe(linear,desc)||desc.width!=width||desc.height!=height||desc.pitch!=pitch)
                throw std::runtime_error("Invalid linear test fixture");
            std::vector<uint8_t> expected;uint32_t decoded_pitch=0;
            DecodeGuestLevel(desc,0,0,0,expected,decoded_pitch);
            for(size_t i=0;i<expected.size();i+=4)std::swap(expected[i],expected[i+2]);
            const auto actual=hulkpocket::vkexp::GuestTexture(linear);
            if(decoded_pitch!=width*4||actual.width!=width||actual.height!=height||actual.rgba!=expected)
                throw std::runtime_error("Fused linear texture conversion differs from reference");
        }
        memory.Write32(tex,0x40000);memory.Write32(tex+4,0x100000);memory.Write32(tex+12,0x01110620);
        const uint32_t pixels[]={0xff4080ff,0xff4080ff,0xff4080ff,0xff4080ff};
        memory.Write(0x80100000,pixels,sizeof(pixels));
        memory.Write32(vb+4,0x100100);
        const Vertex guest_vertices[]={{-.75f,-.75f,.5f,0xffffffff,0,1},{.75f,-.75f,.5f,0xffffffff,1,1},{0,.75f,.5f,0xffffffff,.5f,0}};
        memory.Write(0x80100100,guest_vertices,sizeof(guest_vertices));
        const uint16_t guest_indices[]={2,0,1};memory.Write(ix,guest_indices,sizeof(guest_indices));
        State guest_state{};guest_state.vs_handle=0x142;guest_state.streams[0]={vb,sizeof(Vertex)};
        guest_state.simple[kMColorWriteEnable/4]=0x01010101;
        Assembled assembled{};
        if(!hulkpocket::vkexp::GuestDraw(guest_state,5,0,3,ix,assembled))throw std::runtime_error("Guest assembly failed");
        f.UploadGuestTexture(tex);
        f.Draw(argv[1],false,true,false,false,&guest_state,false,&assembled);
        Expect("guest BGRA texture and indexed geometry",f.Pixel(32,32),{64,128,255,255});
        // Two distinct cache misses must keep their staging bytes alive
        // until both draws complete. The final draw samples the second.
        {
            const uint32_t red[]={0xffff0000,0xffff0000,0xffff0000,0xffff0000};
            const uint32_t green[]={0xff00ff00,0xff00ff00,0xff00ff00,0xff00ff00};
            const auto submits=f.queue_submissions;
            memory.Write(0x80100000,red,sizeof(red));f.UploadGuestTexture(tex);
            f.Draw(argv[1],false,true,false,false,&guest_state,false,&assembled);
            memory.Write(0x80100000,green,sizeof(green));f.UploadGuestTexture(tex);
            f.Draw(argv[1],false,true,false,false,&guest_state,false,&assembled);
            if(f.pending_texture_uploads!=2||f.queue_submissions!=submits)
                throw std::runtime_error("Independent texture uploads submitted early");
            Expect("batched distinct texture uploads",f.Pixel(32,32),{0,255,0,255});
            if(f.queue_submissions!=submits+1||f.pending_texture_uploads||!f.combined_texture_submits)
                throw std::runtime_error("Texture transfers and draws not combined");
            memory.Write(0x80100000,pixels,sizeof(pixels));f.UploadGuestTexture(tex);
        }
        auto raw_decodes_before=f.texture_decodes,raw_hits_before=f.raw_texture_hits,uploads_before=f.texture_uploads;
        f.UploadGuestTexture(tex);f.UploadGuestTexture(tex);
        if(f.texture_decodes!=raw_decodes_before||f.raw_texture_hits!=raw_hits_before+2||f.texture_uploads!=uploads_before)
            throw std::runtime_error("Identical texture was decoded again");
        if(!f.stage_cached[0]||!f.raw_textures[0].bytes.empty()||!f.cache_snapshot_bytes_avoided)
            throw std::runtime_error("Bound cached texture retained redundant source snapshot");
        // A same-address paletted texture must be invalidated on palette
        // changes, even when none of the texture indices change.
        memory.Write32(tex+12,0x01110b20);
        const uint8_t palette_indices[]={1,1,1,1};memory.Write(0x80100000,palette_indices,sizeof(palette_indices));
        std::array<uint32_t,256> pal{};pal[1]=0xff00ff00;
        constexpr uint32_t palette_address=0x80104000;
        memory.Write(palette_address,pal.data(),sizeof(pal));
        f.UploadGuestTexture(tex,0,palette_address);
        f.Draw(argv[1],false,true,false,false,&guest_state,false,&assembled);
        Expect("paletted texture initial color",f.Pixel(32,32),{0,255,0,255});
        raw_decodes_before=f.texture_decodes;f.UploadGuestTexture(tex,0,palette_address);
        if(f.texture_decodes!=raw_decodes_before)throw std::runtime_error("Palette cache missed");
        pal[1]=0xff0000ff;memory.Write(palette_address,pal.data(),sizeof(pal));
        f.UploadGuestTexture(tex,0,palette_address);
        f.Draw(argv[1],false,true,false,false,&guest_state,false,&assembled);
        Expect("palette-only mutation",f.Pixel(32,32),{0,0,255,255});
        // Replace the same resource with a DXT1 red block, exercising
        // decoding and staging upload again, not a constant GPU clear.
        memory.Write32(tex+12,0x01110c20);
        const uint8_t bc[]={0x00,0xf8,0,0,0,0,0,0};memory.Write(0x80100000,bc,sizeof(bc));
        f.UploadGuestTexture(tex);
        f.Draw(argv[1],false,true,false,false,&guest_state,false,&assembled);
        Expect("guest DXT1 sampled texture",f.Pixel(32,32),{255,0,0,255});
        memory.Write32(rt,0x50000);memory.Write32(rt+4,0x102000);
        memory.Write32(rt+12,0x00011221);memory.Write32(rt+16,63|(63<<12)|(3<<24));
        Surface surface{};surface.header=rt;
        hulkpocket::vkexp::StoreColor(surface,f.ColorPixels(),W,H);
        if(memory.Read32(0x80102000+(32*W+32)*4)!=0xffff0000u||
           memory.Read32(0x80102000)!=0xff000000u)throw std::runtime_error("Guest BGRA readback mismatch");
        // Exercise rebuilt 32-bit quad indices and a different texture extent.
        const Vertex quad[]={{-.75f,-.75f,.5f,0xffffffff,0,1},{.75f,-.75f,.5f,0xffffffff,1,1},
                             {.75f,.75f,.5f,0xffffffff,1,0},{-.75f,.75f,.5f,0xffffffff,0,0}};
        memory.Write(0x80100100,quad,sizeof(quad));
        if(!hulkpocket::vkexp::GuestDraw(guest_state,8,0,4,0,assembled)||assembled.index16||assembled.index_count!=6)
            throw std::runtime_error("Xbox quad assembly failed");
        memory.Write32(tex+12,0x02210c20); // 4x4 DXT1, same red block
        f.UploadGuestTexture(tex);
        f.Draw(argv[1],false,true,false,false,&guest_state,false,&assembled);
        Expect("guest quad 32-bit indices and resized texture",f.Pixel(48,16),{255,0,0,255});
        // Independent texture stage descriptors, no alias to stage zero.
        memory.Write32(tex+12,0x01110620);
        const uint32_t second_pixels[]={0xff80ffff,0xff80ffff,0xff80ffff,0xff80ffff};
        memory.Write(0x80100000,second_pixels,sizeof(second_pixels));
        f.UploadGuestTexture(tex,1);
        f.Draw(argv[1],false,true,false,true,&guest_state,false,&assembled);
        Expect("independent Xbox texture stages",f.Pixel(32,32),{128,0,0,255});
        // No precompiled variant has this 16-byte position/diffuse layout.
        struct Compact{float x,y,z;uint32_t rgba;};
        const Compact compact[]={{-.75f,-.75f,.5f,0x80ff00ff},{.75f,-.75f,.5f,0x80ff00ff},{0,.75f,.5f,0x80ff00ff}};
        memory.Write(0x80100100,compact,sizeof(compact));
        guest_state.vs_handle=0x42;guest_state.streams[0].stride=sizeof(Compact);
        for(unsigned slot:{2u,3u,256u,16u,17u,18u,19u})for(unsigned i=0;i<4;++i)guest_state.transforms[slot][i*5]=1;
        guest_state.tss[0][kTssColorOp]=guest_state.tss[0][kTssAlphaOp]=1;
        if(!hulkpocket::vkexp::GuestDraw(guest_state,5,0,3,0,assembled))
            throw std::runtime_error("Compact guest declaration failed");
        auto before=f.shaders.Compiled();
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("runtime compiled compact declaration",f.Pixel(32,32),{255,0,255,128});
        if(f.shaders.Compiled()!=before+2)throw std::runtime_error("Runtime shader compilation missing");
        auto hits=f.shaders.Hits(),local_hits=f.shaders.LocalHits();
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        if(f.shaders.Compiled()!=before+2||f.shaders.Hits()!=hits+2||f.shaders.LocalHits()!=local_hits+2)
            throw std::runtime_error("Runtime shader cache miss");
        guest_state.simple[kMAlphaTestEnable/4]=1;guest_state.simple[kMAlphaFunc/4]=0x204;
        guest_state.simple[kMAlphaRef/4]=200;
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("runtime alpha test discard",f.Pixel(32,32),{0,0,0,255});
        if(f.shaders.Compiled()!=before+3)throw std::runtime_error("Alpha shader variant missing");
        guest_state.simple[kMAlphaRef/4]=100;
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("runtime alpha threshold update",f.Pixel(32,32),{255,0,255,128});
        if(f.shaders.Compiled()!=before+3)throw std::runtime_error("Uniform change recompiled shader");
        // Cube upload, actual six face samples, and mutation of the last
        // face at the same guest address. Restore the existing 2D fixture.
        {
            constexpr uint32_t cube_header=0x10400,cube_phys=0x106000;
            memory.Write32(cube_header,0x40000);memory.Write32(cube_header+4,cube_phys);
            memory.Write32(cube_header+12,0x01110624);memory.Write32(cube_header+16,0);
            const uint32_t face_colors[]={0xffff0000,0xff00ff00,0xff0000ff,0xffffff00,0xffff00ff,0xff00ffff};
            const std::array<int,4> expected[]={{255,0,0,255},{0,255,0,255},{0,0,255,255},{255,255,0,255},{255,0,255,255},{0,255,255,255}};
            for(unsigned face=0;face<6;++face){
                uint32_t px[4];std::fill_n(px,4,face_colors[face]);memory.Write(0x80000000u|cube_phys|(face*128),px,sizeof(px));
            }
            auto cube_state=guest_state;
            cube_state.simple[kMAlphaTestEnable/4]=0;cube_state.vs_handle=0x10142;
            struct CubeVertex{float x,y,z;uint32_t color;float u,v,w;};
            cube_state.streams[0].stride=sizeof(CubeVertex);cube_state.textures[0]=cube_header;
            auto& cs=cube_state.tss[0];cs[kTssColorOp]=cs[kTssAlphaOp]=2;
            cs[kTssColorArg1]=cs[kTssAlphaArg1]=2;cs[kTssResultArg]=1;
            cs[kTssAddressU]=cs[kTssAddressV]=3;cs[kTssMagFilter]=cs[kTssMinFilter]=1;
            const float dirs[6][3]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
            f.UploadGuestTexture(cube_header);f.SetSampler(0,cube_state);
            for(unsigned face=0;face<6;++face){
                const auto* d=dirs[face];
                const CubeVertex verts[]={{-.75f,-.75f,.5f,0xffffffff,d[0],d[1],d[2]},
                    {.75f,-.75f,.5f,0xffffffff,d[0],d[1],d[2]},{0,.75f,.5f,0xffffffff,d[0],d[1],d[2]}};
                memory.Write(0x80100100,verts,sizeof(verts));
                if(!GuestDraw(cube_state,5,0,3,0,assembled))throw std::runtime_error("Cube geometry assembly");
                f.Draw(argv[1],false,false,false,false,&cube_state,false,&assembled,true);
                Expect("Xbox cube face",f.Pixel(32,32),expected[face]);
            }
            const auto decoded=f.texture_decodes;
            f.UploadGuestTexture(cube_header);
            if(f.texture_decodes!=decoded)throw std::runtime_error("Unchanged cube cache miss");
            const uint32_t white[4]={0xffffffff,0xffffffff,0xffffffff,0xffffffff};
            memory.Write(0x80000000u|cube_phys|(5*128),white,sizeof(white));
            f.UploadGuestTexture(cube_header);
            f.Draw(argv[1],false,false,false,false,&cube_state,false,&assembled,true);
            Expect("Cube face mutation",f.Pixel(32,32),{255,255,255,255});
            // Rebind the same header as a 2x2x2 swizzled color volume.
            // Morton order for this extent places z in bit 2.
            memory.Write32(cube_header+12,0x11110631);
            const uint32_t volume[]={0xffff0000,0xffff0000,0xffff0000,0xffff0000,
                                     0xff00ff00,0xff00ff00,0xff00ff00,0xff00ff00};
            memory.Write(0x80000000u|cube_phys,volume,sizeof(volume));
            f.UploadGuestTexture(cube_header);cs[kTssAddressW]=3;f.SetSampler(0,cube_state);
            auto sample_volume=[&](float z,const std::array<int,4>& expected){
                const CubeVertex verts[]={{-.75f,-.75f,.5f,0xffffffff,.25f,.25f,z},
                    {.75f,-.75f,.5f,0xffffffff,.25f,.25f,z},{0,.75f,.5f,0xffffffff,.25f,.25f,z}};
                memory.Write(0x80100100,verts,sizeof(verts));
                if(!GuestDraw(cube_state,5,0,3,0,assembled))throw std::runtime_error("Volume geometry assembly");
                f.Draw(argv[1],false,false,false,false,&cube_state,false,&assembled,true);
                Expect("Xbox volume slice",f.Pixel(32,32),expected);
            };
            sample_volume(.25f,{255,0,0,255});sample_volume(.75f,{0,255,0,255});
            sample_volume(1.25f,{0,255,0,255});
            cs[kTssAddressW]=1;f.SetSampler(0,cube_state);
            sample_volume(1.25f,{255,0,0,255});
            cube_state.ps=std::make_shared<gpu::PixelShader>();cube_state.ps->def[8]=8;cube_state.ps->def[9]=0x1800;
            cube_state.rs[kRsPsTextureModes]=2;
            sample_volume(.75f,{0,255,0,255});cube_state.ps.reset();
            const auto volume_decoded=f.texture_decodes;
            f.UploadGuestTexture(cube_header);
            if(f.texture_decodes!=volume_decoded)throw std::runtime_error("Unchanged volume cache miss");
            memory.Write((0x80000000u|cube_phys)+16,white,sizeof(white));f.UploadGuestTexture(cube_header);
            sample_volume(.75f,{255,255,255,255});
            // Guest-memory integer depth, tested through the shared
            // comparison shader and Vulkan comparison sampler.
            memory.Write32(cube_header+12,0x01112c21);
            const uint16_t d16[]={0xc000,0xc000,0xc000,0xc000};
            memory.Write(0x80000000u|cube_phys,d16,sizeof(d16));
            f.UploadGuestTexture(cube_header);
            cube_state.rs[kRsShadowFunc]=0x204;f.SetSampler(0,cube_state);
            sample_volume(32768.f,{255,255,255,255});
            cube_state.rs[kRsShadowFunc]=0x201;f.SetSampler(0,cube_state);
            sample_volume(32768.f,{0,0,0,0});
            memory.Write32(cube_header+12,0x01112a21);
            const uint32_t d24[]={0xc0000000,0xc0000000,0xc0000000,0xc0000000};
            memory.Write(0x80000000u|cube_phys,d24,sizeof(d24));
            f.UploadGuestTexture(cube_header);
            cube_state.rs[kRsShadowFunc]=0x204;f.SetSampler(0,cube_state);
            cube_state.ps=std::make_shared<gpu::PixelShader>();cube_state.ps->def[8]=8;cube_state.ps->def[9]=0x1800;
            cube_state.rs[kRsPsTextureModes]=2;
            sample_volume(8388608.f,{255,255,255,255});
            cube_state.ps.reset();
            f.UploadGuestTexture(tex);
            if(f.tex_cube[0]||f.tex_depth[0]!=1||f.tex_shadow[0])throw std::runtime_error("Depth/volume view retained on 2D rebind");
            memory.Write(0x80100100,compact,sizeof(compact));
            if(!GuestDraw(guest_state,5,0,3,0,assembled))throw std::runtime_error("Restore compact geometry");
        }
        // Separate submissions, changed guest matrix and geometry, same color
        // and depth attachments. Verify preservation and explicit reset.
        guest_state.simple[kMAlphaTestEnable/4]=0;
        guest_state.rs[kRsZEnable]=1;guest_state.simple[kMZFunc/4]=0x201;
        guest_state.simple[kMZWriteEnable/4]=1;
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Compact next[3];std::memcpy(next,compact,sizeof(next));
        for(auto& v:next){v.z=.75f;v.rgba=0xff00ff00;}
        memory.Write(0x80100100,next,sizeof(next));
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true,true);
        Expect("depth retained across submissions",f.Pixel(32,32),{255,0,255,128});
        guest_state.transforms[256][12]=.9f;
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true,true);
        Expect("color retained across submissions",f.Pixel(32,32),{255,0,255,128});
        Expect("guest world translation",f.Pixel(52,32),{0,255,0,255});
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("explicit new frame clears old color",f.Pixel(32,32),{0,0,0,255});
        Expect("translated geometry on new frame",f.Pixel(52,32),{0,255,0,255});
        // Exact format/size words from the first RP6 Vulkan game session.
        // Synthetic colored halves reveal wrong normalized-vs-texel sampling.
        memory.Commit(0x80200000,0x130000);
        memory.Write32(tex+4,0x200000);memory.Write32(tex+12,0x00011e29);memory.Write32(tex+16,0x271df27f);
        std::vector<uint32_t> movie(640*480);
        for(unsigned y=0;y<480;++y)for(unsigned x=0;x<640;++x)movie[y*640+x]=x<320?0x0000ff00:0x00ff0000;
        memory.Write(0x80200000,movie.data(),movie.size()*4);
        guest_state.vs_handle=0x142;guest_state.streams[0].stride=sizeof(Vertex);
        guest_state.transforms[256][12]=0;guest_state.rs[kRsZEnable]=0;
        guest_state.textures[0]=tex;
        auto& stage=guest_state.tss[0];stage[kTssColorOp]=stage[kTssAlphaOp]=4;
        stage[kTssColorArg1]=stage[kTssAlphaArg1]=2;stage[kTssColorArg2]=stage[kTssAlphaArg2]=0;
        stage[kTssResultArg]=1;stage[kTssAddressU]=stage[kTssAddressV]=3;
        stage[kTssMinFilter]=stage[kTssMagFilter]=2;
        const Vertex screen[]={{-.75f,-.75f,.5f,0xffffffff,0,480},{.75f,-.75f,.5f,0xffffffff,640,480},
                               {.75f,.75f,.5f,0xffffffff,640,0},{-.75f,.75f,.5f,0xffffffff,0,0}};
        memory.Write(0x80100100,screen,sizeof(screen));
        if(!GuestDraw(guest_state,8,0,4,0,assembled))throw std::runtime_error("Linear movie assembly failed");
        f.UploadGuestTexture(tex);f.SetSampler(0,guest_state);
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("RP6 linear XRGB left",f.Pixel(16,32),{0,255,0,255});
        Expect("RP6 linear XRGB right",f.Pixel(48,32),{255,0,0,255});
        std::fill(movie.begin(),movie.end(),0x000000ff);
        memory.Write(0x80200000,movie.data(),movie.size()*4);
        f.UploadGuestTexture(tex);f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("updated movie same address",f.Pixel(16,32),{0,0,255,255});
        // Guest swizzled 16x16 chain, each lower level red, base green.
        memory.Write32(tex+4,0x200000);memory.Write32(tex+12,0x04450620);memory.Write32(tex+16,0);
        std::vector<uint32_t> mips(256+64+16+4+1,0xffff0000);
        std::fill_n(mips.begin(),256,0xff00ff00);memory.Write(0x80200000,mips.data(),mips.size()*4);
        const Vertex repeat[]={{-.75f,-.75f,.5f,0xffffffff,0,32},{.75f,-.75f,.5f,0xffffffff,32,32},
                               {.75f,.75f,.5f,0xffffffff,32,0},{-.75f,.75f,.5f,0xffffffff,0,0}};
        memory.Write(0x80100100,repeat,sizeof(repeat));
        if(!GuestDraw(guest_state,8,0,4,0,assembled))throw std::runtime_error("Mip geometry failed");
        f.UploadGuestTexture(tex);stage[kTssMipFilter]=0;f.SetSampler(0,guest_state);
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("guest mip disabled",f.Pixel(32,32),{0,255,0,255});
        stage[kTssMipFilter]=1;f.SetSampler(0,guest_state);
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("guest mip minification",f.Pixel(32,32),{255,0,0,255});
        stage[kTssMipFilter]=0;stage[kTssMaxMipLevel]=1;
        f.SetSampler(0,guest_state);
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("Xbox maximum mip level selects lower mip",f.Pixel(32,32),{255,0,0,255});
        stage[kTssMaxMipLevel]=0;
        stage[kTssAddressU]=stage[kTssAddressV]=4;stage[kTssBorderColor]=0xffffffff;
        f.SetSampler(0,guest_state);
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("Xbox exact white border",f.Pixel(32,32),{255,255,255,255});
        stage[kTssBorderColor]=0xff000000;f.SetSampler(0,guest_state);
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("Xbox changed black border",f.Pixel(32,32),{0,0,0,255});
        {
            // NV2A address 5 (CLAMP_OGL, RP6 6c37438 effect pass): same image as
            // CLAMP_TO_EDGE (3); the linear-filter case is reported once.
            stage[kTssAddressU]=stage[kTssAddressV]=3;stage[kTssBorderColor]=0;f.SetSampler(0,guest_state);
            f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
            const auto clamp_edge=f.Pixel(32,32);
            if(f.clamp_ogl_reported)throw std::runtime_error("CLAMP_OGL reported without address 5");
            stage[kTssAddressU]=stage[kTssAddressV]=5;f.SetSampler(0,guest_state);
            f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
            Expect("NV2A CLAMP_OGL as clamp to edge",f.Pixel(32,32),{clamp_edge[0],clamp_edge[1],clamp_edge[2],clamp_edge[3]});
            if(!f.clamp_ogl_reported)throw std::runtime_error("Linear CLAMP_OGL not reported");
            stage[kTssAddressU]=6;std::string why;
            try{f.SetSampler(0,guest_state);}catch(const std::invalid_argument& e){why=e.what();}
            if(why!="Unsupported Vulkan address mode 6")throw std::runtime_error("Unknown address mode accepted or misreported");
        }
        stage[kTssAddressU]=stage[kTssAddressV]=3;stage[kTssBorderColor]=0;
        stage[kTssMipFilter]=1;stage[kTssMipLodBias]=std::bit_cast<uint32_t>(1.f);
        f.SetSampler(0,guest_state);
        if(std::bit_cast<float>(f.stage_sampler_keys[0][6])!=std::min(1.f,f.limits.maxSamplerLodBias))
            throw std::runtime_error("Xbox mip bias cache key mismatch");
        stage[kTssMipLodBias]=0;f.SetSampler(0,guest_state);
        stage[kTssMinFilter]=3;stage[kTssMaxAnisotropy]=4;
        if(f.sampler_anisotropy){
            f.SetSampler(0,guest_state);
            if(std::bit_cast<float>(f.stage_sampler_keys[0][9])!=std::min(4.f,f.limits.maxSamplerAnisotropy))
                throw std::runtime_error("Anisotropy cache key mismatch");
            f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
            (void)f.Pixel(32,32); // driver accepts actual sampling
        }else{
            bool unavailable=false;
            try{f.SetSampler(0,guest_state);}catch(const std::invalid_argument&){unavailable=true;}
            if(!unavailable)throw std::runtime_error("Unsupported anisotropy accepted");
        }
        stage[kTssMinFilter]=2;stage[kTssMaxAnisotropy]=1;f.SetSampler(0,guest_state);
        raw_decodes_before=f.texture_decodes;f.UploadGuestTexture(tex);
        if(f.texture_decodes!=raw_decodes_before)throw std::runtime_error("Unchanged mip chain decoded again");
        std::fill(mips.begin()+256,mips.end(),0xff0000ff);
        memory.Write(0x80200000,mips.data(),mips.size()*4);
        f.UploadGuestTexture(tex);
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("lower mip mutation invalidates raw cache",f.Pixel(32,32),{0,0,255,255});
        {
            // Content texture cache: alternating guest contents A/B/A decode
            // A once, rebind B and A without decode, upload or GPU submit, and
            // still sample the exact content.
            const auto mips_b=mips;auto mips_a=mips;std::fill(mips_a.begin(),mips_a.end(),0xff00ff00u);
            auto bind=[&](const decltype(mips)& m){memory.Write(0x80200000,m.data(),m.size()*4);f.UploadGuestTexture(tex);};
            const auto decodes=f.texture_decodes,uploads=f.texture_uploads,hits=f.texture_cache_hits;
            bind(mips_a);f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
            Expect("texture cache miss decodes new content",f.Pixel(32,32),{0,255,0,255});
            const auto submits=f.queue_submissions;
            bind(mips_b);
            if(f.queue_submissions!=submits)throw std::runtime_error("Texture cache hit submitted GPU work");
            f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
            Expect("texture cache hit restores earlier content",f.Pixel(32,32),{0,0,255,255});
            bind(mips_a);f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
            Expect("texture cache hit alternates content",f.Pixel(32,32),{0,255,0,255});
            if(f.texture_decodes-decodes!=1||f.texture_uploads-uploads!=1||f.texture_cache_hits-hits!=2)
                throw std::runtime_error("Texture cache counts");
            if(f.texture_index.size()!=f.texture_cache.size()||!f.texture_index_candidates||!f.texture_index_lookups)
                throw std::runtime_error("Texture index and content cache disagree");
            // Keep A/B hits, then exercise a high-churn key while one older
            // version remains bound to another stage.
            f.PruneTextureVersions();
            bind(mips_b);f.UploadGuestTexture(tex,1);
            auto* protected_version=f.stage_cached[1];
            const auto key=protected_version->key;
            const auto evictions=f.texture_version_evictions;
            for(unsigned i=0;i<Fixture::TextureVersionLimit+4;++i){
                auto changed=mips_a;
                std::fill(changed.begin(),changed.end(),0xff000000u|(i+1)*0x00010101u);
                bind(changed);
            }
            auto* newest=f.stage_cached[0];
            f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
            f.PruneTextureVersions();
            if(f.texture_index.count(key)>Fixture::TextureVersionLimit||f.texture_version_evictions<=evictions||
               f.stage_cached[0]!=newest||f.stage_cached[1]!=protected_version||f.texture_index.size()!=f.texture_cache.size())
                throw std::runtime_error("Texture version prune or bound entry lifetime");
            const auto color=unsigned(Fixture::TextureVersionLimit+4);
            Expect("version pruning preserves newest draw",f.Pixel(32,32),{int(color),int(color),int(color),255});
            const auto before_rebind=f.texture_decodes;
            bind(mips_b);
            if(f.texture_decodes!=before_rebind)throw std::runtime_error("Bound older version was not retained");
            f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
            Expect("version pruning preserves older bound content",f.Pixel(32,32),{0,0,255,255});
            // Force LRU eviction with a full-budget request, retaining bound
            // entries only; the index must not keep dangling pointers.
            f.EvictTexturesFor(Fixture::TextureCacheBytes);
            if(f.texture_index.size()!=f.texture_cache.size())throw std::runtime_error("Stale texture index after eviction");
            for(const auto& [key,entry]:f.texture_index)if(!entry||entry->key!=key||std::none_of(f.texture_cache.begin(),f.texture_cache.end(),[&](const auto& p){return p.get()==entry;}))
                throw std::runtime_error("Dangling texture index after eviction");
            bind(mips_b); // leave the stage as the following tests expect
            // Sampler cache: returning to a known key reuses the sampler.
            const auto creates=f.sampler_creates;
            stage[kTssMinFilter]=1;f.SetSampler(0,guest_state);
            stage[kTssMinFilter]=2;f.SetSampler(0,guest_state);
            if(f.sampler_creates-creates>1||!f.sampler_cache_hits)throw std::runtime_error("Sampler cache reuse");
        }
        // Fixed-function packed Xbox normal declaration, actual guest material and light.
        guest_state.textures[0]=0;stage[kTssColorOp]=stage[kTssAlphaOp]=1;
        guest_state.vs_handle=1;guest_state.vs=std::make_shared<gpu::VertexShader>();
        guest_state.vs->inputs[0]={0,0,0x32};guest_state.vs->inputs[2]={0,12,0x16};
        guest_state.vs->inputs[9]={0,16,0x22};guest_state.vs->stream_stride[0]=sizeof(Vertex);
        const Vertex lit[]={{-.75f,-.75f,.5f,511u<<22,0,1},{.75f,-.75f,.5f,511u<<22,1,1},{0,.75f,.5f,511u<<22,.5f,0}};
        memory.Write(0x80100100,lit,sizeof(lit));
        guest_state.rs[kRsLighting]=1;guest_state.light_enable=1;
        guest_state.material[0]=guest_state.material[3]=1;
        auto& light=guest_state.lights[0];light[0]=3;light[1]=std::bit_cast<uint32_t>(1.f);light[18]=std::bit_cast<uint32_t>(-1.f);
        if(!GuestDraw(guest_state,5,0,3,0,assembled))throw std::runtime_error("Packed lighting assembly failed");
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("guest directional light",f.Pixel(32,32),{255,0,0,255});
        // Lit draw with linear table fog (as captured on RP6): fog blends
        // after lighting; clip z 0.5 in [0,1] gives an even mix with blue.
        guest_state.rs[kRsFogEnable]=1;guest_state.rs[kRsFogTableMode]=3;
        guest_state.rs[kRsFogStart]=std::bit_cast<uint32_t>(0.f);guest_state.rs[kRsFogEnd]=std::bit_cast<uint32_t>(1.f);
        guest_state.rs[kRsFogDensity]=std::bit_cast<uint32_t>(1.f);guest_state.rs[kRsFogColor]=0xff0000ff;
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        {
            const auto fogged=f.Pixel(32,32);
            if(fogged[0]<126||fogged[0]>129||fogged[1]!=0||fogged[2]<126||fogged[2]>129||fogged[3]!=255){
                std::fprintf(stderr,"lit linear fog got %d,%d,%d,%d\n",fogged[0],fogged[1],fogged[2],fogged[3]);
                throw std::runtime_error("lit linear fog");
            }
        }
        guest_state.rs[kRsFogEnable]=0;guest_state.rs[kRsFogTableMode]=0;
        {
            // Two-sided fixed lighting (RP6 first-phase draw, cull none).
            // Front faces: directional light -> red. Back faces: reversed
            // normal (unlit) plus back material emissive green.
            using namespace hulkpocket;
            guest_state.rs[kRsTwoSidedLighting]=1;
            bool rejected=false;
            try{gpu::DrawConstants probe{};vkexp::BackMaterialConstants(guest_state,probe);}
            catch(const std::logic_error&){rejected=true;}
            if(!rejected)throw std::runtime_error("Two-sided lighting accepted without back material");
            // Lit alpha is the diffuse material alpha (back[3]); emissive green, power 4.
            std::array<float,17> back{};back[3]=1;back[13]=1;back[15]=1;back[16]=4;
            if(!StoreBackMaterial(guest_state,back))throw std::runtime_error("Back material rejected");
            gpu::DrawConstants packed_back{};vkexp::BackMaterialConstants(guest_state,packed_back);
            if(packed_back.pc[3][1]!=1||packed_back.pc[4][0]!=4)throw std::runtime_error("Back material constants");
            // Fixed pixel shaders must not read pc[] (it carries the back material).
            gpu::TexInfo none[4]{};
            {
                auto text=gpu::PixelHlsl(gpu::MakePixelKey(guest_state,none));
                const std::string decl="float4 pc[18];";
                const auto at=text.find(decl);
                if(at==std::string::npos)throw std::runtime_error("Combiner constant declaration changed");
                text.erase(at,decl.size());
                if(text.find("pc[")!=std::string::npos)throw std::runtime_error("Fixed pixel shader reads combiner constants");
            }
            std::array<uint8_t,4> seen[2];
            const uint32_t faces[2]={0x900,0x901};
            for(unsigned i=0;i<2;++i){
                guest_state.rs[kRsFrontFace]=faces[i];
                f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
                seen[i]=f.Pixel(32,32);
            }
            const std::array<uint8_t,4> red{255,0,0,255},green{0,255,0,255};
            if(!((seen[0]==red&&seen[1]==green)||(seen[0]==green&&seen[1]==red))){
                std::fprintf(stderr,"two-sided got %d,%d,%d / %d,%d,%d\n",seen[0][0],seen[0][1],seen[0][2],seen[1][0],seen[1][1],seen[1][2]);
                throw std::runtime_error("two-sided front/back colours");
            }
            // gl_FrontFacing must agree with D3D culling: culling the back
            // winding keeps the red (front) triangle and removes the green one.
            for(unsigned i=0;i<2;++i){
                guest_state.rs[kRsFrontFace]=faces[i];
                guest_state.rs[kRsCullMode]=faces[i]==0x900?0x901:0x900;
                f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
                const std::array<int,4> want=seen[i]==red?std::array<int,4>{255,0,0,255}:std::array<int,4>{0,0,0,255};
                Expect(seen[i]==red?"cull keeps D3D front face":"cull removes D3D back face",f.Pixel(32,32),want);
            }
            guest_state.rs[kRsTwoSidedLighting]=0;guest_state.rs[kRsFrontFace]=0;guest_state.rs[kRsCullMode]=0;
            guest_state.transforms[kBackMaterialPowerSlot].fill(0);guest_state.transforms[kBackMaterialColorSlot].fill(0);
        }
        light[18]=std::bit_cast<uint32_t>(1.f);
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("guest reversed light",f.Pixel(32,32),{0,0,0,255});
        // Reflection coordinates consume the normal matrix even with lighting off.
        State reflection{};reflection.transforms[2][0]=reflection.transforms[2][5]=reflection.transforms[2][10]=reflection.transforms[2][15]=1;
        reflection.transforms[3]=reflection.transforms[2];reflection.transforms[256]=reflection.transforms[2];
        reflection.transforms[256][0]=2;reflection.transforms[256][5]=4;
        reflection.tss[0][kTssTexCoordIndex]=0x30000;
        gpu::DrawConstants reflection_constants{};
        FixedTransforms(reflection,reflection_constants);
        if(reflection_constants.wvn[0]!=.5f||reflection_constants.wvn[5]!=.25f||reflection_constants.wvn[10]!=1.f)
            throw std::runtime_error("Unlit reflection normal matrix missing");
        // Synthetic Xbox vertex microcode: mov oPos,v0; mov oD0,c[96].
        // Position is already in guest screen units, including depth scale.
        guest_state.rs[kRsLighting]=0;guest_state.light_enable=0;
        guest_state.vs->inputs.fill({});guest_state.vs->inputs[0]={0,0,0x42};
        guest_state.vs->stream_stride[0]=16;guest_state.streams[0].stride=16;
        guest_state.vs->program_type=0x2078;
        guest_state.vs->program={0,(1u<<21)|0x1b,2u<<26,0xf800,
                                 0,(1u<<21)|(96u<<13)|0x1b,3u<<26,0xf819};
        const float sv[3][4]={{8,56,.5f,1},{56,56,.5f,1},{32,8,.5f,1}};
        memory.Write(0x80100100,sv,sizeof(sv));guest_state.zscale=1;
        guest_state.vsc[96]={.25f,1.f,0.f,1.f};
        if(!GuestDraw(guest_state,5,0,3,0,assembled))throw std::runtime_error("Vertex program assembly failed");
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("programmable vertex constant",f.Pixel(32,32),{64,255,0,255});
        auto shader_count=f.shaders.Compiled();
        auto pipeline_count=f.pipeline_creates,cache_hits=f.pipeline_hits;
        guest_state.vsc[96]={0.f,.25f,1.f,1.f};
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("updated vertex constant",f.Pixel(32,32),{0,64,255,255});
        if(f.shaders.Compiled()!=shader_count)throw std::runtime_error("Vertex constant update recompiled shader");
        const auto valid_word=guest_state.vs->program[1];
        guest_state.vs->program[1]=(valid_word&~(15u<<21))|(15u<<21);
        bool invalid_opcode=false;
        try{(void)f.shaders.Vertex(guest_state,assembled);}catch(const std::invalid_argument&){invalid_opcode=true;}
        guest_state.vs->program[1]=valid_word;
        if(!invalid_opcode||f.shaders.Compiled()!=shader_count)
            throw std::runtime_error("Mutated vertex program bypassed validation");
        (void)f.shaders.Vertex(guest_state,assembled);
        if(f.pipeline_creates!=pipeline_count||f.pipeline_hits!=cache_hits+1)
            throw std::runtime_error("Constant-only draw failed to reuse pipeline");
        guest_state.viewport={0,0,64,64,0,1};
        guest_state.scissor_count=1;guest_state.scissors={32,0,64,64};
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true,true,true);
        if(f.pipeline_creates!=pipeline_count)throw std::runtime_error("Dynamic scissor recreated pipeline");
        guest_state.scissor_count=0;
        // Final Xbox combiner: D = C0, G = C1.a. Independent pixel buffer.
        guest_state.ps=std::make_shared<gpu::PixelShader>();
        guest_state.ps->def[8]=0x00000001;guest_state.ps->def[9]=0x00001200;
        guest_state.simple[kMPsFinalConstant0/4]=0xff804020;
        guest_state.simple[kMPsFinalConstant1/4]=0x80000000;
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("programmable final combiner",f.Pixel(32,32),{128,64,32,128});
        pipeline_count=f.pipeline_creates;
        guest_state.simple[kMPsFinalConstant0/4]=0xff20ff40;
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        if(f.pipeline_creates!=pipeline_count)throw std::runtime_error("Pixel constant update recreated pipeline");
        Expect("updated pixel constant",f.Pixel(32,32),{32,255,64,128});
        // Reconstruct the very same shader from NV2A writes, including
        // explicit zero stage mode; an incomplete register set must fail.
        hulkpocket::Nv2aConstantCursor cursor{};
        std::vector<hulkpocket::Nv2aMethod> words={{kMPsCombinerCount,0},{kMPsFinalAbcd,1},
            {kMPsFinalEfgh,0x1200},{kMPsFinalConstant0,0xff20ff40},{kMPsFinalConstant1,0x80000000},{0x1e70,0}};
        auto partial=words;partial.pop_back();
        hulkpocket::ApplyNv2aState(guest_state,cursor,partial,true);
        bool rejected_partial=false;
        try{(void)hulkpocket::CaptureNv2aCombiner(guest_state,cursor,0x10000);}catch(const std::logic_error&){rejected_partial=true;}
        if(!rejected_partial)throw std::runtime_error("Incomplete NV2A shader accepted");
        hulkpocket::ApplyNv2aState(guest_state,cursor,{{0x1e70,0}},true);
        guest_state.ps=hulkpocket::CaptureNv2aCombiner(guest_state,cursor,0x10000);
        guest_state.rs[kRsPsTextureModes]=guest_state.ps->def[54];
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("captured NV2A pixel combiner",f.Pixel(32,32),{32,255,64,128});
        {
            // RP6 89aa057: the XDK pushed the pixel shader except the final
            // combiner (0x288/0x28C) and texture modes (0x1E70), which its
            // replaced draw path writes. Those come from the title's
            // X_D3DPIXELSHADERDEF; pushed program registers must agree with it.
            hulkpocket::Nv2aConstantCursor partial_cursor{};
            auto partial_state=guest_state;
            hulkpocket::ApplyNv2aState(partial_state,partial_cursor,{{kMPsCombinerCount,0},
                {kMPsFinalConstant0,0xff20ff40},{kMPsFinalConstant1,0x80000000}},true);
            std::array<uint32_t,60> def{};def[8]=0x00000001;def[9]=0x00001200;def[53]=0;def[54]=0;
            def[43]=0x11111111; // constant: the pushed value wins
            std::string why;
            try{(void)hulkpocket::CaptureNv2aCombiner(partial_state,partial_cursor,0x10002);}
            catch(const std::logic_error& e){why=e.what();}
            if(why.find("Incomplete NV2A pixel shader state: 0288 never pushed")==std::string::npos)
                throw std::runtime_error("Missing combiner register not named");
            std::vector<uint32_t> filled;
            guest_state.ps=hulkpocket::CaptureNv2aCombiner(partial_state,partial_cursor,0x10002,def.data(),&filled);
            if(filled!=std::vector<uint32_t>{0x0288,0x028c,0x1e70})throw std::runtime_error("Definition fill list mismatch");
            if(guest_state.ps->def[43]!=0xff20ff40)throw std::runtime_error("Pushed constant replaced by definition");
            guest_state.simple=partial_state.simple;
            guest_state.rs[kRsPsTextureModes]=guest_state.ps->def[54];
            f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
            Expect("pixel shader from pushes plus title definition",f.Pixel(32,32),{32,255,64,128});
            // A pushed program register that disagrees with the definition stops.
            hulkpocket::ApplyNv2aState(partial_state,partial_cursor,{{kMPsFinalAbcd,0x00000002}},true);
            why.clear();
            try{(void)hulkpocket::CaptureNv2aCombiner(partial_state,partial_cursor,0x10002,def.data(),&filled);}
            catch(const std::logic_error& e){why=e.what();}
            if(why.find("0288=00000002 disagrees with pixel shader definition 00000001")==std::string::npos)
                throw std::runtime_error("Disagreeing pushed combiner register accepted");
        }
        {
            // One general combiner stage in the shape of the title's run-time
            // xps.1.1 effect shaders (Thunderclap graphics-backend.md: tex,
            // dp3, mad, mul_x2, _bx2): r0 = dp3_x2(c0_bx2, c1), final D = r0,
            // G = final c1.a. c1 holds the colour pass luminance weights.
            // c0 bytes (255,128,191) expand to (1, 1/255, 127/255); c1 bytes
            // (64,159,32)/255; 2 x dot = 0.6319 -> 161.
            hulkpocket::Nv2aConstantCursor stage_cursor{};
            hulkpocket::ApplyNv2aState(guest_state,stage_cursor,{
                {kMPsCombinerCount,1},
                {kMPsRgbInputs,(0x41u<<24)|(0x02u<<16)},   // A = c0 EXPAND_NORMAL, B = c1
                {kMPsRgbOutputs,(0x12u<<12)|(12u<<4)},     // AB dot, SHIFTLEFT_1, AB -> r0
                {kMPsAlphaInputs,0},{kMPsAlphaOutputs,0},
                {kMPsConstant0,0xffff80bf},{kMPsConstant1,0x80409f20},
                {kMPsFinalAbcd,12},{kMPsFinalEfgh,0x1200},
                {kMPsFinalConstant0,0},{kMPsFinalConstant1,0x80000000},{0x1e70,0}},true);
            guest_state.ps=hulkpocket::CaptureNv2aCombiner(guest_state,stage_cursor,0x10001);
            guest_state.rs[kRsPsTextureModes]=guest_state.ps->def[54];
            f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
            Expect("general combiner dp3 _bx2 x2",f.Pixel(32,32),{161,161,161,128});
            // HALFBIAS_NORMAL on A, UNSIGNED_INVERT on B, SHIFTLEFT_1_BIAS out:
            // A = c0 - 0.5 = (0.5, 0.00196, 0.24902), B = 1 - c1 =
            // (191,96,223)/255; dot = 0.59302; (dot - 0.5) x 2 = 0.18604 -> 47.
            hulkpocket::ApplyNv2aState(guest_state,stage_cursor,{
                {kMPsRgbInputs,(0x81u<<24)|(0x22u<<16)},
                {kMPsRgbOutputs,(0x1au<<12)|(12u<<4)}},true);
            guest_state.ps=hulkpocket::CaptureNv2aCombiner(guest_state,stage_cursor,0x10001);
            f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
            Expect("general combiner halfbias invert bias-shift",f.Pixel(32,32),{47,47,47,128});
        }
        guest_state.ps.reset();
        // Upload the actual synthetic microcode through the NV2A window,
        // split across packets, starting at a nonzero instruction slot.
        const auto original=guest_state.vs->program;
        hulkpocket::ApplyNv2aState(guest_state,cursor,{{0x1e94,2},{0x1e9c,3},{0x1ea0,3}},true);
        for(unsigned i=0;i<4;++i)hulkpocket::ApplyNv2aState(guest_state,cursor,{{0xb00+i*4,original[i]}},true);
        bool short_program=false;
        try{(void)hulkpocket::CaptureNv2aVertexProgram(cursor,2);}catch(const std::logic_error&){short_program=true;}
        if(!short_program)throw std::runtime_error("Incomplete vertex upload accepted");
        for(unsigned i=4;i<8;++i)hulkpocket::ApplyNv2aState(guest_state,cursor,{{0xb00+(i-4)*4,original[i]}},true);
        guest_state.vs->program=hulkpocket::CaptureNv2aVertexProgram(cursor,2);
        if(guest_state.vs->program!=original)throw std::runtime_error("NV2A vertex upload differs");
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("captured NV2A vertex program",f.Pixel(32,32),{0,64,255,255});
        // Program mode with the privileged (192-constant) range, as the XDK emits it.
        hulkpocket::ApplyNv2aState(guest_state,cursor,{{0x1e94,6}},true);
        if(hulkpocket::CaptureNv2aVertexProgram(cursor,2)!=original||!cursor.execution_range_priv)
            throw std::runtime_error("Privileged-range program mode not captured");
        f.Draw(argv[1],false,false,false,false,&guest_state,false,&assembled,true);
        Expect("captured NV2A vertex program, priv range",f.Pixel(32,32),{0,64,255,255});
        {
            bool rejected=false;
            try{hulkpocket::ApplyNv2aState(guest_state,cursor,{{0x1e94,3}},true);}
            catch(const std::logic_error& e){rejected=std::string(e.what()).find("00000003")!=std::string::npos;}
            if(!rejected)throw std::runtime_error("Invalid transform mode accepted or not reported");
        }
        {
            // XDK SetRenderTarget packet from RP6 f22580f (bloom target 320x240,
            // no depth): NOP/WAIT_FOR_IDLE around the surface writes, CONTROL0,
            // depth/stencil test off, line width, AA control disabled.
            hulkpocket::Nv2aConstantCursor rt_cursor{};
            auto rt_state=guest_state;
            const std::vector<hulkpocket::Nv2aMethod> packet={
                {0x0100,0},{0x020c,0x500},{0x0100,0},{0x0110,0},{0x0100,0},{0x0210,0x0309b000},
                {0x0100,0},{0x0110,0},{0x0100,0},{0x0214,0},{0x0100,0},{0x0110,0},
                {0x0290,0x00100001},{0x030c,0},{0x032c,0},{0x0208,0x128},{0x0380,8},{0x1d7c,0xffff0000},
                {0x0200,0x01400000},{0x0204,0x00f00000},{0x02b4,0},{0x02c0,0x01400000},{0x02e0,0x00f00000},
                {0x0a20,0x3f080000},{0x0a24,0x3f080000},{0x0a28,0},{0x0a2c,0},{0x0394,0},{0x0398,0x4b7fffff}};
            hulkpocket::ApplyNv2aState(rt_state,rt_cursor,packet,true);
            if(rt_state.simple[0x0290/4]!=0x00100001||rt_state.simple[0x1d7c/4]!=0xffff0000||
               rt_state.simple[0x020c/4]!=0x500||rt_cursor.surface_pending!=0x0f)
                throw std::runtime_error("SetRenderTarget packet not retained");
            auto reject=[&](uint32_t m,uint32_t v,const char* text){
                auto s=guest_state;hulkpocket::Nv2aConstantCursor c{};std::string why;
                try{hulkpocket::ApplyNv2aState(s,c,{{m,v}},true);}catch(const std::logic_error& e){why=e.what();}
                if(why.find(text)==std::string::npos)
                    throw std::runtime_error(std::string("NV2A method accepted or misreported: ")+text);
            };
            reject(0x0100,1,"NO_OPERATION with argument 00000001");
            reject(0x0110,2,"WAIT_FOR_IDLE with argument 00000002");
            reject(0x0130,1,"FLIP_STALL with argument 00000001");
            {auto s=guest_state;hulkpocket::Nv2aConstantCursor c{};hulkpocket::ApplyNv2aState(s,c,{{0x0130,0}},true);}
            reject(0x0290,0x00010001,"CONTROL0 00010001");   // Z perspective (W buffer)
            reject(0x0290,0x00001000,"CONTROL0 00001000");   // float Z
            reject(0x030c,2,"depth/stencil test enable");
            reject(0x0380,64u<<3,"line width");
            reject(0x1d7c,0xffff0001,"anti-aliasing control FFFF0001");
            {
                // NV097_SET_EYE_VECTOR before the effect pass (RP6 2e807f2).
                auto s=guest_state;hulkpocket::Nv2aConstantCursor c{};
                hulkpocket::ApplyNv2aState(s,c,{{0x181c,0x3f0f286c},{0x1820,0x3eaf286c},{0x1824,0x3dca1af3}},true);
                if(!c.eye_vector_seen||c.eye_vector[0]!=std::bit_cast<float>(0x3f0f286cu)||
                   c.eye_vector[2]!=std::bit_cast<float>(0x3dca1af3u)||s.simple[0x1820/4]!=0x3eaf286c)
                    throw std::runtime_error("NV2A eye vector not retained");
                std::string why;
                try{auto s2=guest_state;hulkpocket::Nv2aConstantCursor c2{};
                    hulkpocket::ApplyNv2aState(s2,c2,{{0x1820,0x7fc00000}},true);}
                catch(const std::invalid_argument& e){why=e.what();}
                if(why.find("Nonfinite NV2A eye vector 1820=7FC00000")==std::string::npos)
                    throw std::runtime_error("Nonfinite eye vector accepted");
            }
            std::printf("XDK SetRenderTarget packet: %zu methods retained, strict rejections reported\n",packet.size());
        }
        hulkpocket::ApplyNv2aState(guest_state,cursor,{{0x1e94,0}},true);
        bool wrong_mode=false;
        try{(void)hulkpocket::CaptureNv2aVertexProgram(cursor,2);}catch(const std::logic_error&){wrong_mode=true;}
        if(!wrong_mode)throw std::runtime_error("Fixed mode accepted as programmable");
        bool bad=false;
        try{hulkpocket::vkexp::GuestDraw(guest_state,5,0,3,0x1ffff,assembled);}catch(const std::out_of_range&){bad=true;}
        if(!bad)throw std::runtime_error("Uncommitted index span accepted");
        memory.Write32(tex+12,0x01110620);memory.Write32(tex+16,0);memory.Write32(tex+4,0x10ffff);bad=false;
        try{f.UploadGuestTexture(tex);}catch(const std::out_of_range&){bad=true;}
        if(!bad)throw std::runtime_error("Uncommitted texture span accepted");
        // Vary stencil reference (baked state) to exceed the cache bound.
        // The synchronous fixture must evict old pipelines without leaking.
        State cache_state{};cache_state.simple[kMColorWriteEnable/4]=0x01010101;
        cache_state.rs[kRsStencilEnable]=1;cache_state.rs[kRsStencilFail]=0x1e00;
        cache_state.simple[kMStencilFunc/4]=0x207;cache_state.simple[kMStencilPass/4]=0x1e00;
        cache_state.simple[kMStencilZFail/4]=0x1e00;
        // Reference and compare mask are 8-bit each; combine them so the loop
        // yields PipelineLimit+2 distinct pipelines for any limit <= 65534.
        static_assert(VulkanCore::PipelineLimit+2<=65536);
        for(unsigned i=0;i<VulkanCore::PipelineLimit+2;++i){
            cache_state.simple[kMStencilRef/4]=i&255;
            cache_state.simple[kMStencilMask/4]=255-(i>>8);
            f.Draw(argv[1],false,false,false,false,&cache_state);
        }
        if(f.pipelines.size()!=VulkanCore::PipelineLimit)throw std::runtime_error("Vulkan pipeline cache not bounded");
        Expect("pipeline cache eviction",f.Pixel(32,32),{0,255,0,255});
        // Warm both pipeline variants after eviction stress above. A cache
        // miss at the capacity limit legitimately flushes pending work.
        // Isolate the readback batching test from that eviction behavior.
        f.Draw(argv[1],false,false,false);
        f.Draw(argv[1],false,false,true);
        f.FlushBatch();
        // Multiple submissions may update color without forcing host transfers.
        auto copies=f.readback_copies,readback_hits_before=f.readback_hits,draws=f.draw_submissions;
        auto clear_draw_submits=f.queue_submissions;
        f.ClearFrame(0xf3,0xff0000ff,1,0);
        f.Draw(argv[1],false,false,false);
        f.Draw(argv[1],false,false,true);
        if(f.pending_clears!=1||f.queue_submissions!=clear_draw_submits)
            throw std::runtime_error("Clear and draws did not share command recording");
        if(f.readback_copies!=copies||f.draw_submissions!=draws+2)
            throw std::runtime_error("Draw or clear forced eager readback");
        auto readback_submits=f.queue_submissions,readback_batches=f.draw_batches;
        if(f.pending_draws!=2)throw std::runtime_error("Missing pending draws before readback");
        Expect("deferred readback newest color",f.Pixel(32,32),{128,0,127,191});
        if(f.readback_copies!=copies+1)throw std::runtime_error("Missing deferred color transfer");
        if(f.queue_submissions!=readback_submits+1||f.draw_batches!=readback_batches+1||f.pending_draws)
            throw std::runtime_error("Readback failed to coalesce with pending draws");
        Expect("cached readback same frame",f.Pixel(0,0),{0,0,255,255});
        f.ClearFrame(3,0,1,0);
        Expect("depth clear retains CPU color",f.Pixel(32,32),{128,0,127,191});
        if(f.readback_copies!=copies+1||f.readback_hits!=readback_hits_before+2)
            throw std::runtime_error("Repeated color queries or depth clear transferred color");
        f.ClearFrame(0xf0,0xff123456,1,0);
        Expect("clear invalidates cached readback",f.Pixel(32,32),{18,52,86,255});
        if(f.readback_copies!=copies+2)throw std::runtime_error("Color clear did not invalidate readback");
        // Distinct per-draw vertex and constant storage, one submission
        // for multiple ordered draws. Explicit flush does not read color.
        auto submits=f.queue_submissions,batches=f.draw_batches;
        const auto passes=f.render_pass_begins,reuses=f.render_pass_reuses;
        const auto vp_skips=f.viewport_skips,sc_skips=f.scissor_skips,bc_skips=f.blend_constant_skips;
        f.Draw(argv[1],false,false,false);
        f.Draw(argv[1],false,false,true,false,nullptr,false,nullptr,false,true);
        if(f.queue_submissions!=submits||f.pending_draws!=2)
            throw std::runtime_error("Vulkan draw batch submitted too early");
        if(f.render_pass_begins!=passes+1||f.render_pass_reuses!=reuses+1||!f.pass_open)
            throw std::runtime_error("Compatible draws did not share one pass");
        if(f.viewport_skips!=vp_skips+1||f.scissor_skips!=sc_skips+1||f.blend_constant_skips!=bc_skips+1)
            throw std::runtime_error("Redundant dynamic state was not suppressed");
        f.FlushBatch();
        if(f.dynamic_state_valid)throw std::runtime_error("Dynamic state survived command retirement");
        if(f.queue_submissions!=submits+1||f.draw_batches!=batches+1||f.pending_draws)
            throw std::runtime_error("Vulkan batch did not submit exactly once");
        Expect("batched distinct vertex colors",f.Pixel(32,32),{128,127,0,191});
        submits=f.queue_submissions;
        // Telemetry is cumulative per core (the PERF report reads totals),
        // and earlier cases already filled extended slots on this core.
        // Assert this batch's own contribution, not process-wide totals.
        const auto extended_before=f.extended_draws,budget_flushes_before=f.extended_budget_flushes;
        for(unsigned i=0;i<VulkanCore::BatchLimit;++i)f.Draw(argv[1],false,false,false);
        if(f.pending_draws!=VulkanCore::BatchLimit||f.queue_submissions!=submits)
            throw std::runtime_error("Extended batch flushed at old boundary");
        for(unsigned i=VulkanCore::BatchLimit;i<VulkanCore::MaxBatchLimit;++i)f.Draw(argv[1],false,false,false);
        if(f.peak_pending_draws!=VulkanCore::MaxBatchLimit||f.extended_draws-extended_before!=VulkanCore::MaxBatchLimit-VulkanCore::BatchLimit||
           f.extended_geometry_capacity>VulkanCore::ExtendedGeometryBudget||f.extended_budget_flushes!=budget_flushes_before)
            throw std::runtime_error("Extended batch telemetry mismatch");
        if(f.pending_draws||f.queue_submissions!=submits+1)
            throw std::runtime_error("Vulkan batch limit failed");
        Expect("bounded batch final color",f.Pixel(32,32),{0,255,0,255});
        {
            // CPU-read buffers prefer a cached coherent memory type when the
            // device offers one for them; upload staging stays as before.
            VkMemoryRequirements req{};vkGetBufferMemoryRequirements(f.dev,f.readback.b,&req);
            const auto cached=f.FindType(req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
            if(f.readback.cached!=(cached!=VulkanCore::NoMemoryType)||
               f.host_read_buffers_cached+f.host_read_buffers_uncached==0||
               (f.readback.cached&&!f.host_read_buffers_cached))
                throw std::runtime_error("Readback buffer memory type preference");
            // ReplaceColor fills the CPU mirror directly and only streams into
            // staging. The mirror and a forced GPU re-read must both equal the
            // swapped input, with guest row padding ignored.
            const uint32_t pitch=f.W*4+16;
            std::vector<uint8_t> bgra(size_t(pitch)*f.H,0xEE);
            for(uint32_t y=0;y<f.H;++y)for(uint32_t x=0;x<f.W;++x){
                auto* p=bgra.data()+size_t(y)*pitch+size_t(x)*4;
                p[0]=uint8_t(x*3);p[1]=uint8_t(y*5);p[2]=uint8_t(x^y);p[3]=uint8_t(255-x);
            }
            const auto restores=f.restore_noops;
            f.ReplaceColor(bgra.data(),pitch);
            if(f.restore_noops!=restores||!f.readback_valid)throw std::runtime_error("ReplaceColor did not upload");
            auto check=[&](const uint8_t* rgba,const char* what){
                for(uint32_t y=0;y<f.H;++y)for(uint32_t x=0;x<f.W;++x){
                    const auto* p=bgra.data()+size_t(y)*pitch+size_t(x)*4;const auto* q=rgba+(size_t(y)*f.W+x)*4;
                    if(q[0]!=p[2]||q[1]!=p[1]||q[2]!=p[0]||q[3]!=p[3])
                        throw std::runtime_error(std::string(what)+" differs after ReplaceColor");
                }
            };
            check(static_cast<const uint8_t*>(f.readback.data),"CPU readback mirror");
            f.readback_valid=false;
            check(f.ColorPixels(),"GPU color re-read");
            // Unchanged bytes stay a no-op, and the next frame starts green again.
            f.ReplaceColor(bgra.data(),pitch);
            if(f.restore_noops!=restores+1)throw std::runtime_error("Identical ReplaceColor was not a no-op");
            std::puts("readback memory preference and ReplaceColor mirror: exact");
        }
        static_assert(VulkanCore::GeometryGrowth(64,32)==0);
        static_assert(VulkanCore::GeometryGrowth(32,64)==32);
        // Every slot now contains the current base descriptors. Reusing
        // them after the fence with identical bindings needs no copies.
        const auto descriptor_copies=f.descriptor_copies,descriptor_calls=f.descriptor_copy_calls;
        f.Draw(argv[1],false,false,false);
        f.Draw(argv[1],false,false,false);
        f.FlushBatch();
        if(f.descriptor_copies!=descriptor_copies||f.descriptor_copy_calls!=descriptor_calls)
            throw std::runtime_error("Unchanged idle descriptor slots recopied");
        Expect("reused descriptor slots",f.Pixel(32,32),{0,255,0,255});
        // A-B-A binding changes must reuse the first immutable set, not
        // rewrite it. Dynamic uniform/vertex slots remain independent.
        const auto reuse_before=f.descriptor_set_reuses;
        f.Draw(argv[1],false,false,false);
        const auto original_view=f.stage_cached[0]?f.stage_cached[0]->image.view:f.textures[0].view;
        VkDescriptorImageInfo image{VK_NULL_HANDLE,original_view==f.textures[1].view?f.textures[0].view:f.textures[1].view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet=f.set;write.dstBinding=2;write.descriptorCount=1;write.descriptorType=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;write.pImageInfo=&image;
        f.WriteDescriptor(write);
        f.Draw(argv[1],false,false,false);
        image.imageView=original_view;f.WriteDescriptor(write);
        const auto copies_before=f.descriptor_copies;
        f.Draw(argv[1],false,false,true,false,nullptr,false,nullptr,false,true);
        if(f.batch_descriptor_sets.size()!=2||f.descriptor_set_reuses!=reuse_before+1||f.descriptor_copies!=copies_before)
            throw std::runtime_error("A-B-A immutable descriptor reuse failed");
        f.FlushBatch();
        if(!f.batch_descriptor_sets.empty())throw std::runtime_error("Descriptor batch lifetime not reset");
        Expect("immutable descriptor distinct dynamic offsets",f.Pixel(32,32),{128,127,0,191});
        // Clear-only readback, interleaved draw/clear ordering and bounded
        // clear count: do not conflate cleared attachments with empty work.
        submits=f.queue_submissions;
        f.ClearFrame(0xf0,0xff010203,1,0);
        f.ClearFrame(0xf0,0xff123456,1,0);
        if(f.pending_clears!=2||f.queue_submissions!=submits)
            throw std::runtime_error("Clear-only recording submitted early");
        Expect("batched clear-only newest color",f.Pixel(32,32),{18,52,86,255});
        if(f.HasPendingCommands()||f.queue_submissions!=submits+1)
            throw std::runtime_error("Clear-only readback did not coalesce");
        submits=f.queue_submissions;
        f.Draw(argv[1],false,false,false);
        f.ClearFrame(0xf0,0xff102030,1,0);
        f.Draw(argv[1],false,false,true,false,nullptr,false,nullptr,false,true);
        if(f.queue_submissions!=submits||f.pending_draws!=2||f.pending_clears!=1)
            throw std::runtime_error("Draw-clear-draw batch submitted early");
        Expect("interleaved clear outside triangle",f.Pixel(0,0),{16,32,48,255});
        // Existing blend regression establishes the exact center blend;
        // verify this ordering against a separate explicitly flushed run.
        auto interleaved=f.Pixel(32,32);
        f.merge_passes=false;
        f.Draw(argv[1],false,false,false);f.FlushBatch();
        f.ClearFrame(0xf0,0xff102030,1,0);f.FlushBatch();
        f.Draw(argv[1],false,false,true,false,nullptr,false,nullptr,false,true);
        Expect("interleaved draw clear reference",f.Pixel(32,32),
            {interleaved[0],interleaved[1],interleaved[2],interleaved[3]});
        f.merge_passes=true;
        submits=f.queue_submissions;
        for(unsigned i=0;i<VulkanCore::BatchLimit;++i)f.ClearFrame(0xf0,0xff000000u|i,1,0);
        if(f.HasPendingCommands()||f.queue_submissions!=submits+1)
            throw std::runtime_error("Clear recording bound failed");
        Expect("bounded clear last color",f.Pixel(32,32),{0,0,uint8_t(VulkanCore::BatchLimit-1),255});
        std::printf("Vulkan pipelines created=%llu reused=%llu resident=%zu\n",
            (unsigned long long)f.pipeline_creates,(unsigned long long)f.pipeline_hits,f.pipelines.size());
        }
        // Invoke the same Xbox D3D8 ABI bridge that drives the GLES runtime.
        // No direct fixture calls for this sequence.
        {
            hulkpocket::XboxGuestAddressSpace bridge_mem;
            bridge_mem.Commit(0x20000,0x10000);bridge_mem.Commit(0x80110000,0x10000);
            VulkanBridgeBackend backend;hulkpocket::XbeD3d8Bridge bridge(bridge_mem,backend);
            bridge.Initialize(64,64);
            constexpr uint32_t surface=0x20100,buffer=0x20200;
            bridge_mem.Write32(surface,0x50000);bridge_mem.Write32(surface+4,0x110000);
            bridge_mem.Write32(surface+12,0x00011221);bridge_mem.Write32(surface+16,63|(63<<12)|(3<<24));
            bridge_mem.Write32(buffer,0x40000);bridge_mem.Write32(buffer+4,0x114000);
            struct Compact{float x,y,z;uint32_t rgba;};
            const Compact compact[]={{-.75f,-.75f,.5f,0x80ff00ff},{.75f,-.75f,.5f,0x80ff00ff},{0,.75f,.5f,0x80ff00ff}};
            bridge_mem.Write(0x80114000,compact,sizeof(compact));
            X86Context cpu{};
            auto call=[&](std::string_view name,std::initializer_list<uint32_t> args){
                cpu.esp=0x2f000;bridge_mem.Write32(cpu.esp,0x20000);
                unsigned n=0;for(auto v:args)bridge_mem.Write32(cpu.esp+4+4*n++,v);
                bridge.Call(name,cpu,hulkpocket::D3dAbi::Stdcall(unsigned(args.size())));
                if(cpu.eax||cpu.esp!=0x2f004+4*args.size())throw std::runtime_error("D3D8 ABI stack mismatch");
            };
            call("D3DDevice_SetRenderTarget",{surface,0});
            call("D3DDevice_Clear",{0,0,0xf0,0xff0000ff,std::bit_cast<uint32_t>(1.f),0});
            call("D3DDevice_SetStreamSource",{0,buffer,sizeof(Compact)});
            call("D3DDevice_SetVertexShader",{0x42});
            call("D3DDevice_DrawVertices",{5,0,3});
            if(bridge.Present(surface)!=1||
               bridge_mem.Read32(0x80110000+(32*64+32)*4)!=0x80ff00ff||
               bridge_mem.Read32(0x80110000)!=0xff0000ff)
                throw std::runtime_error("D3D8 Vulkan ABI frame mismatch");
            // Real swap-style physical backing rotation behind the same header.
            {
                gpu::ScopedGuestMemory scope(bridge_mem);
                bridge_mem.Write32(surface+4,0x118000);
                bridge.BindInitialTargets(surface,0);
                backend.BeginRotatedFrame(bridge.Snapshot().rt);
                call("D3DDevice_Clear",{0,0,0xf0,0xff00ff00,std::bit_cast<uint32_t>(1.f),0});
                if(bridge.Present(surface)!=2||bridge_mem.Read32(0x80118000)!=0xff00ff00)
                    throw std::runtime_error("Vulkan rotated frame mismatch");
                bridge_mem.Write32(surface+4,0x110000);
                bridge.BindInitialTargets(surface,0);
                backend.BeginRotatedFrame(bridge.Snapshot().rt);
                backend.RestoreRotatedColor(bridge.Snapshot().rt);
                if(backend.ReadPixel(32,32)!=std::array<uint8_t,4>{255,0,255,128}||
                   bridge.Present(surface)!=3||bridge_mem.Read32(0x80110000+(32*64+32)*4)!=0x80ff00ff)
                    throw std::runtime_error("Vulkan restored frame mismatch");
            }
            // Auxiliary effect target (smaller extent, color only, as the title's
            // 320x240/160x120 effects): render there, return to the main target;
            // the auxiliary color must reach guest memory and the main frame stay.
            {
                gpu::ScopedGuestMemory scope(bridge_mem);
                constexpr uint32_t aux=0x20140;
                bridge_mem.Write32(aux,0x50000);bridge_mem.Write32(aux+4,0x11c000);
                bridge_mem.Write32(aux+12,0x00011221);bridge_mem.Write32(aux+16,31|(31<<12)|(1<<24));
                // D3DVIEWPORT8 {X,Y,Width,Height,MinZ,MaxZ} for each target, as the title sets it.
                auto viewport=[&](uint32_t w,uint32_t h){
                    const uint32_t vp[6]={0,0,w,h,std::bit_cast<uint32_t>(0.f),std::bit_cast<uint32_t>(1.f)};
                    bridge_mem.Write(0x20180,vp,sizeof(vp));call("D3DDevice_SetViewport",{0x20180});
                };
                call("D3DDevice_SetRenderTarget",{aux,0});viewport(32,32);
                call("D3DDevice_Clear",{0,0,0xf0,0xff00ff00,std::bit_cast<uint32_t>(1.f),0});
                call("D3DDevice_DrawVertices",{5,0,3});
                call("D3DDevice_SetRenderTarget",{surface,0});viewport(64,64);
                if(bridge.Present(surface)!=4)throw std::runtime_error("Present after auxiliary target");
                if(bridge_mem.Read32(0x8011c000)!=0xff00ff00||bridge_mem.Read32(0x8011c000+(16*32+16)*4)!=0x80ff00ff)
                    throw std::runtime_error("Auxiliary target color not written back");
                if(backend.ReadPixel(32,32)!=std::array<uint8_t,4>{255,0,255,128}||
                   bridge_mem.Read32(0x80110000+(32*64+32)*4)!=0x80ff00ff||bridge_mem.Read32(0x80110000)!=0xff0000ff)
                    throw std::runtime_error("Main frame disturbed by auxiliary target");
                // No depth surface bound (SetRenderTarget(aux, NULL), as the
                // title's bloom target, RP6 f22580f): ZENABLE/STENCILENABLE left
                // set in the D3D mirror do not apply, the draw lands, and the
                // guest render states are untouched.
                call("D3DDevice_SetRenderTarget",{aux,0});viewport(32,32);
                call("D3DDevice_Clear",{0,0,0xf0,0xff0000ff,std::bit_cast<uint32_t>(1.f),0});
                auto st=bridge.Snapshot();st.rs[gpu::kRsZEnable]=1;st.rs[gpu::kRsStencilEnable]=1;
                if(st.zs.header)throw std::runtime_error("Auxiliary fixture unexpectedly has depth");
                {gpu::Assembled as{};if(!gpu::Assemble(st,5,0,3,nullptr,as))throw std::runtime_error("Aux assembly failed");
                 backend.DrawAssembled(st,5,0,3,nullptr,as);}
                if(st.rs[gpu::kRsZEnable]!=1||st.rs[gpu::kRsStencilEnable]!=1)
                    throw std::runtime_error("Auxiliary draw changed caller render states");
                call("D3DDevice_SetRenderTarget",{surface,0});viewport(64,64);
                (void)bridge.Present(surface); // leaving the aux target writes its color back
                std::printf("aux without depth: corner %08X centre %08X\n",
                    bridge_mem.Read32(0x8011c000),bridge_mem.Read32(0x8011c000+(16*32+16)*4));
                if(bridge_mem.Read32(0x8011c000)!=0xff0000ff||bridge_mem.Read32(0x8011c000+(16*32+16)*4)!=0x80ff00ff)
                    throw std::runtime_error("Auxiliary draw without depth surface not rendered");
                // With a depth surface bound, depth tests on an auxiliary
                // target are still rejected, not ignored. Only the header
                // matters for this check; the rejection precedes any use.
                call("D3DDevice_SetRenderTarget",{aux,0});viewport(32,32);
                st=bridge.Snapshot();st.rs[gpu::kRsZEnable]=1;st.zs.header=0x20400;
                std::string why;
                try{gpu::Assembled as{};if(gpu::Assemble(st,5,0,3,nullptr,as))backend.DrawAssembled(st,5,0,3,nullptr,as);}
                catch(const std::logic_error& e){why=e.what();}
                if(why.find("depth/stencil test unsupported: zenable=1")==std::string::npos)
                    throw std::runtime_error("Auxiliary depth test with depth surface accepted");
                call("D3DDevice_SetRenderTarget",{surface,0});viewport(64,64);
                if(backend.PerfCounters().find("vk_devices=1")==std::string::npos)throw std::runtime_error("Bridge did not share Vulkan device");
                std::printf("auxiliary target: 32x32 effect pass written back, main frame intact (%s)\n",backend.PerfCounters().c_str()+1);
            }
            // Feed two actual Xbox texture headers and a final combiner
            // through the live capture path, not direct fixture bindings.
            {
                using namespace gpu;
                gpu::ScopedGuestMemory scope(bridge_mem);
                constexpr uint32_t device=0x24000,decl=0x27000,ps=0x27200,scratch=0x28000;
                constexpr uint32_t tex0=0x20300,tex1=0x20400;
                constexpr uint32_t format=0x01110629;
                for(unsigned st=0;st<2;++st){
                    auto tex=st?tex1:tex0,physical=0x115000+st*0x100;
                    bridge_mem.Write32(tex,0x40000);bridge_mem.Write32(tex+4,physical);bridge_mem.Write32(tex+12,format);
                    uint32_t colors[4];std::fill_n(colors,4,st?0xff80ffff:0xffff8040);
                    bridge_mem.Write(0x80000000|physical,colors,sizeof(colors));
                    bridge_mem.Write32(device+0xf88+4*st,tex);
                }
                bridge_mem.Write32(device+0x794,decl);bridge_mem.Write32(device+0x784,ps);
                bridge_mem.Write32(decl+4,0x400);
                gpu::VertexShader layout;gpu::FvfInputs(0x142,layout);
                for(unsigned k=0;k<16;++k)if(layout.inputs[k].stream>=0){
                    auto at=decl+0x14+16*k;auto in=layout.inputs[k];
                    bridge_mem.Write32(at,uint32_t(in.stream));bridge_mem.Write32(at+4,in.offset);bridge_mem.Write32(at+8,in.type);
                }
                for(unsigned tr:{0u,1u,6u})for(unsigned k=0;k<4;++k)
                    bridge_mem.Write32(device+0xc60+64*tr+20*k,std::bit_cast<uint32_t>(1.f));
                bridge_mem.Write32(device+0xee8,64);bridge_mem.Write32(device+0xeec,64);
                bridge_mem.Write32(device+0xef4,std::bit_cast<uint32_t>(1.f));
                bridge_mem.Write32(device+0xef8,std::bit_cast<uint32_t>(.53125f));bridge_mem.Write32(device+0xefc,std::bit_cast<uint32_t>(.53125f));
                const Vertex tri[]={{-.75f,-.75f,.5f,0xffffffff,0,1},{.75f,-.75f,.5f,0xffffffff,1,1},{0,.75f,.5f,0xffffffff,.5f,0}};
                bridge_mem.Write(0x80114000,tri,sizeof(tri));call("D3DDevice_SetStreamSource",{0,buffer,sizeof(Vertex)});
                auto state=bridge.Snapshot();
                for(unsigned st=0;st<2;++st){
                    auto& t=state.tss[st];t[kTssAddressU]=t[kTssAddressV]=3;
                    t[kTssMinFilter]=t[kTssMagFilter]=1;
                }
                bridge.AdoptLiveSetters(state);
                std::vector<hulkpocket::Nv2aMethod> packet={{0x1b00,0x115000},{0x1b04,format},
                    {0x1b40,0x115100},{0x1b44,format},{kMPsCombinerCount,0},{kMPsFinalAbcd,0x08090000},
                    {kMPsFinalEfgh,0x1800},{kMPsFinalConstant0,0},{kMPsFinalConstant1,0},{0x1e70,0x21}};
                for(unsigned k=0;k<packet.size();++k){
                    bridge_mem.Write32(scratch+8*k,(1u<<18)|packet[k].method);bridge_mem.Write32(scratch+8*k+4,packet[k].value);
                }
                bridge.ApplyPush(scratch,scratch+8*packet.size(),true);
                if(bridge.SyncFixedDiffuseShader(device,true)!=0x142)throw std::runtime_error("Multi-stage capture declaration mismatch");
                if(bridge.VerifyGuestGeometry(5,0,3,0)!=3)throw std::runtime_error("Multi-stage geometry mismatch");
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("live two-stage captured combiner",backend.ReadPixel(32,32),{128,128,64,255});
                {
                    // A texture left bound on a stage whose mode does not sample
                    // (modes 0x21: stage 2 mode 0) is ignored, as NV2A does (RP6
                    // c12dc75); it is dropped from the draw, the image is unchanged.
                    std::vector<hulkpocket::Nv2aMethod> stage2={{0x1b80,0x115000},{0x1b84,format}};
                    for(unsigned k=0;k<stage2.size();++k){
                        bridge_mem.Write32(scratch+8*k,(1u<<18)|stage2[k].method);bridge_mem.Write32(scratch+8*k+4,stage2[k].value);
                    }
                    bridge.ApplyPush(scratch,scratch+8*stage2.size(),true);
                    bridge_mem.Write32(device+0xf88+8,tex0);
                    bridge.SyncFixedDiffuseShader(device,true);
                    if(bridge.Snapshot().textures[2])throw std::runtime_error("Unsampled stage texture kept in the draw");
                    bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                    Expect("unsampled stage texture ignored",backend.ReadPixel(32,32),{128,128,64,255});
                    bridge_mem.Write32(device+0xf88+8,0);
                }
                {
                    // Pass-through vertex shader object (flags 0x0002, no function
                    // data) as the title's effect-pass DrawVerticesUP (RP6 ee2e8bd):
                    // the program comes from the NV2A upload, length from its final
                    // flag. Declaration: v0 float4 screen XYZRHW, v9 float2, stride 24.
                    const uint32_t saved_ps=bridge_mem.Read32(device+0x784);
                    bridge_mem.Write32(device+0x784,0);
                    for(unsigned st=0;st<2;++st)bridge_mem.Write32(device+0xf88+4*st,0);
                    constexpr uint32_t pass=0x27600;
                    for(unsigned k=0;k<0x14+16*16;k+=4)bridge_mem.Write32(pass+k,0);
                    bridge_mem.Write32(pass+4,0x2);bridge_mem.Write32(pass+16,2);
                    for(unsigned k=0;k<16;++k)bridge_mem.Write32(pass+0x14+16*k+8,2);
                    bridge_mem.Write32(pass+0x14,0);bridge_mem.Write32(pass+0x14+4,0);bridge_mem.Write32(pass+0x14+8,0x42);
                    bridge_mem.Write32(pass+0x14+16*9,0);bridge_mem.Write32(pass+0x14+16*9+4,16);bridge_mem.Write32(pass+0x14+16*9+8,0x22);
                    bridge_mem.Write32(device+0x794,pass);
                    const float quad[4][6]={{8,8,.5f,1,0,0},{56,8,.5f,1,1,0},{8,56,.5f,1,0,1},{56,56,.5f,1,1,1}};
                    bridge_mem.Write(0x80114000,quad,sizeof(quad));
                    // mov oPos,v0; mov oD0,c[96] (final) uploaded at slot 2.
                    const uint32_t prog[8]={0,(1u<<21)|0x1b,2u<<26,0xf800,0,(1u<<21)|(96u<<13)|0x1b,3u<<26,0xf819};
                    std::vector<hulkpocket::Nv2aMethod> upload={{0x1e94,6},{0x1e9c,2},{0x1ea0,2},{0x1ea4,96},
                        {0xb80,std::bit_cast<uint32_t>(.25f)},{0xb84,std::bit_cast<uint32_t>(1.f)},{0xb88,0},{0xb8c,std::bit_cast<uint32_t>(1.f)}};
                    for(unsigned k=0;k<8;++k)upload.push_back({0xb00+4*k,prog[k]});
                    for(unsigned k=0;k<upload.size();++k){
                        bridge_mem.Write32(scratch+8*k,(1u<<18)|upload[k].method);bridge_mem.Write32(scratch+8*k+4,upload[k].value);
                    }
                    bridge.ApplyPush(scratch,scratch+8*upload.size(),true);
                    call("D3DDevice_Clear",{0,0,0xf0,0xff0000ff,std::bit_cast<uint32_t>(1.f),0});
                    bridge.SyncFixedDiffuseShader(device,true);
                    if(bridge.Snapshot().vs->program.size()!=8)throw std::runtime_error("Pass-through program length mismatch");
                    if(bridge.VerifyGuestGeometry(6,0,4,0)!=4)throw std::runtime_error("Pass-through geometry mismatch");
                    bridge.ReplayCapturedShaderDiagnostic(6,0,4,0,true);
                    Expect("pass-through vertex shader object",backend.ReadPixel(32,32),{64,255,0,255});
                    Expect("pass-through outside quad",backend.ReadPixel(2,2),{0,0,255,255});
                    {
                        // RP6 916f341: the skin program reads v10 without a stream;
                        // NV2A uses the current SET_VERTEX_DATA4UB value. Bytes are
                        // X (low) .. W: FF4080C0 -> (192,128,64,255)/255.
                        const uint32_t reads_v10[8]={0,(1u<<21)|0x1b,2u<<26,0xf800,0,(1u<<21)|(10u<<9)|0x1b,2u<<26,0xf819};
                        std::vector<hulkpocket::Nv2aMethod> v10={{0x1968,0xff4080c0},{0x1e9c,2}};
                        for(unsigned k=0;k<8;++k)v10.push_back({0xb00+4*k,reads_v10[k]});
                        for(unsigned k=0;k<v10.size();++k){
                            bridge_mem.Write32(scratch+8*k,(1u<<18)|v10[k].method);bridge_mem.Write32(scratch+8*k+4,v10[k].value);
                        }
                        bridge.ApplyPush(scratch,scratch+8*v10.size(),true);
                        bridge.SyncFixedDiffuseShader(device,true);
                        call("D3DDevice_Clear",{0,0,0xf0,0xff0000ff,std::bit_cast<uint32_t>(1.f),0});
                        bridge.ReplayCapturedShaderDiagnostic(6,0,4,0,true);
                        Expect("program reads current v10 without a stream",backend.ReadPixel(32,32),{192,128,64,255});
                        // Restore the oD0 = c96 program for the checks below.
                        std::vector<hulkpocket::Nv2aMethod> back={{0x1e9c,2}};
                        for(unsigned k=0;k<8;++k)back.push_back({0xb00+4*k,prog[k]});
                        for(unsigned k=0;k<back.size();++k){
                            bridge_mem.Write32(scratch+8*k,(1u<<18)|back[k].method);bridge_mem.Write32(scratch+8*k+4,back[k].value);
                        }
                        bridge.ApplyPush(scratch,scratch+8*back.size(),true);
                    }
                    // Without a final instruction in the upload the object is refused.
                    // The upload cursor (0x1E9C), not the method address, picks the word:
                    // rewrite slot 3 without its final flag; slot 4 was never written.
                    std::vector<hulkpocket::Nv2aMethod> unterminated={{0x1e9c,3},{0xb00,prog[4]},{0xb04,prog[5]},{0xb08,prog[6]},{0xb0c,0xf818}};
                    for(unsigned k=0;k<unterminated.size();++k){
                        bridge_mem.Write32(scratch+8*k,(1u<<18)|unterminated[k].method);bridge_mem.Write32(scratch+8*k+4,unterminated[k].value);
                    }
                    bridge.ApplyPush(scratch,scratch+8*unterminated.size(),true);
                    std::string why;
                    try{bridge.SyncFixedDiffuseShader(device,true);}catch(const std::logic_error& e){why=e.what();}
                    if(why.find("pass-through")==std::string::npos)throw std::runtime_error("Unterminated pass-through program accepted");
                    // Restore the fixed fixture: program mode off, FVF declaration,
                    // pixel shader, textures and the triangle stream.
                    bridge_mem.Write32(scratch,(1u<<18)|0x1e94);bridge_mem.Write32(scratch+4,0);
                    bridge.ApplyPush(scratch,scratch+8,true);
                    bridge_mem.Write32(device+0x794,decl);bridge_mem.Write32(device+0x784,saved_ps);
                    bridge_mem.Write32(device+0xf88,tex0);bridge_mem.Write32(device+0xf8c,tex1);
                    bridge_mem.Write(0x80114000,tri,sizeof(tri));
                    call("D3DDevice_Clear",{0,0,0xf0,0xff0000ff,std::bit_cast<uint32_t>(1.f),0});
                    std::printf("pass-through vertex shader: captured %zu-word program drawn\n",size_t(8));
                }
                {
                    // D3DRS_PSTEXTUREMODES (136) comes from the guest render table at
                    // draw sync: SetPixelShader's copy or the title's later override
                    // (RP6 1cb2f07). Restore the fixture state afterwards.
                    const auto saved=bridge.Snapshot();
                    constexpr uint32_t streams_tab=0x29000,render_tab=0x29200,texture_tab=0x29600;
                    for(uint32_t k=0;k<16*12;k+=4)bridge_mem.Write32(streams_tab+k,0);
                    for(uint32_t k=0;k<(gpu::kRsPsTextureModes+1)*4;k+=4)bridge_mem.Write32(render_tab+k,saved.rs[k/4]);
                    for(uint32_t k=0;k<4*gpu::kTssCount*4;k+=4)bridge_mem.Write32(texture_tab+k,saved.tss[k/4/gpu::kTssCount][(k/4)%gpu::kTssCount]);
                    bridge_mem.Write32(streams_tab,sizeof(Vertex));bridge_mem.Write32(streams_tab+8,buffer);
                    bridge_mem.Write32(render_tab+gpu::kRsPsTextureModes*4,0x00000421);
                    bridge.SyncGuestDrawTables(streams_tab,render_tab,texture_tab);
                    if(bridge.Snapshot().rs[gpu::kRsPsTextureModes]!=0x00000421)
                        throw std::runtime_error("D3DRS_PSTEXTUREMODES not read from the guest render table");
                    bridge.AdoptLiveSetters(saved);
                    call("D3DDevice_SetStreamSource",{0,buffer,sizeof(Vertex)});
                    std::printf("guest render table: PSTEXTUREMODES synced at draw\n");
                }
                {
                    // Collect mode: a rejected method is dropped from its packet,
                    // the rest applies, and the reason is counted once. Default
                    // (strict) mode still rejects the whole packet.
                    std::vector<hulkpocket::Nv2aMethod> mixed={{0x0a20,0x3f080000},{0x1d7c,0xffff0001},{0x0a24,0x3f080000}};
                    for(unsigned k=0;k<mixed.size();++k){
                        bridge_mem.Write32(scratch+8*k,(1u<<18)|mixed[k].method);bridge_mem.Write32(scratch+8*k+4,mixed[k].value);
                    }
                    bool strict=false;
                    try{bridge.ApplyPush(scratch,scratch+8*mixed.size(),true);}catch(const std::logic_error&){strict=true;}
                    if(!strict)throw std::runtime_error("Strict mode accepted a rejected method");
                    hulkpocket::collect_log.Enable(true);
                    bridge.ApplyPush(scratch,scratch+8*mixed.size(),true);
                    bridge.ApplyPush(scratch,scratch+8*mixed.size(),true);
                    const auto applied=bridge.Snapshot();
                    if(applied.simple[0x0a20/4]!=0x3f080000||applied.simple[0x0a24/4]!=0x3f080000||applied.simple[0x1d7c/4]==0xffff0001)
                        throw std::runtime_error("Collect mode did not apply the valid methods only");
                    if(hulkpocket::collect_log.Distinct()!=1||hulkpocket::collect_log.Total()!=2)
                        throw std::runtime_error("Collect mode reason count mismatch");
                    hulkpocket::collect_log.Summary();
                    hulkpocket::collect_log.Enable(false);
                }
                bridge_mem.Write32(tex1+4,0x115200);
                bool mismatched=false;
                try{bridge.SyncFixedDiffuseShader(device,true);}catch(const std::logic_error&){mismatched=true;}
                if(!mismatched)throw std::runtime_error("Mismatched stage one NV2A texture accepted");
                bridge_mem.Write32(tex1+4,0x115100);
                // Move the same geometry into the right half, using actual
                // XDK viewport words. Then restrict it with an API scissor.
                call("D3DDevice_Clear",{0,0,0xf0,0xff0000ff,std::bit_cast<uint32_t>(1.f),0});
                bridge_mem.Write32(device+0xee0,32);bridge_mem.Write32(device+0xee8,32);
                bridge.SyncFixedDiffuseShader(device,true);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("partial viewport center",backend.ReadPixel(48,32),{128,128,64,255});
                Expect("partial viewport outside",backend.ReadPixel(16,32),{0,0,255,255});
                call("D3DDevice_Clear",{0,0,0xf0,0xff0000ff,std::bit_cast<uint32_t>(1.f),0});
                constexpr uint32_t rect=0x27300;
                uint32_t sc[4]={48,0,64,64};bridge_mem.Write(rect,sc,sizeof(sc));
                call("D3DDevice_SetScissors",{1,0,rect});
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("scissor inside",backend.ReadPixel(50,32),{128,128,64,255});
                Expect("scissor excludes covered pixel",backend.ReadPixel(44,32),{0,0,255,255});
                uint32_t clear_rect[4]={48,28,54,36};bridge_mem.Write(rect,clear_rect,sizeof(clear_rect));
                call("D3DDevice_Clear",{1,rect,0xf0,0xff00ff00,std::bit_cast<uint32_t>(1.f),0});
                Expect("rectangle clear inside",backend.ReadPixel(50,32),{0,255,0,255});
                Expect("rectangle clear preserves outside",backend.ReadPixel(44,32),{0,0,255,255});
                // Stencil-only mark followed by a color pass through the
                // marked region, as used in a shadow volume pipeline.
                constexpr uint32_t depth_surface=0x20500;
                bridge_mem.Write32(depth_surface,0x50000);bridge_mem.Write32(depth_surface+4,0x11c000);
                bridge_mem.Write32(depth_surface+12,0x00012e21);bridge_mem.Write32(depth_surface+16,63|(63<<12)|(3<<24));
                call("D3DDevice_SetRenderTarget",{surface,depth_surface});
                call("D3DDevice_SetScissors",{0,0,0});
                bridge_mem.Write32(device+0xee0,0);bridge_mem.Write32(device+0xee8,64);
                bridge.SyncFixedDiffuseShader(device,true);
                call("D3DDevice_Clear",{0,0,0xf3,0xff0000ff,std::bit_cast<uint32_t>(1.f),0});
                auto mask_state=bridge.Snapshot();mask_state.rs[kRsStencilEnable]=1;
                mask_state.rs[kRsStencilFail]=0x1e00;
                mask_state.simple[kMColorWriteEnable/4]=0;
                bridge.AdoptLiveSetters(mask_state);
                std::vector<hulkpocket::Nv2aMethod> stencil_words={{kMStencilFunc,0x207},{kMStencilRef,1},
                    {kMStencilMask,255},{kMStencilWriteMask,255},{kMStencilPass,0x1e01},{kMStencilZFail,0x1e00}};
                auto write_packet=[&](const std::vector<hulkpocket::Nv2aMethod>& p){
                    for(unsigned k=0;k<p.size();++k){
                        bridge_mem.Write32(scratch+8*k,(1u<<18)|p[k].method);bridge_mem.Write32(scratch+8*k+4,p[k].value);
                    }
                    bridge.ApplyPush(scratch,scratch+8*p.size(),true);
                };
                write_packet(stencil_words);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("stencil mark preserves color",backend.ReadPixel(32,32),{0,0,255,255});
                // Larger fullscreen triangle makes the stencil, rather than
                // geometry coverage, responsible for rejecting corner pixels.
                const Vertex large[]={{-1,-1,.5f,0xffffffff,0,1},{3,-1,.5f,0xffffffff,1,1},{-1,3,.5f,0xffffffff,0,0}};
                bridge_mem.Write(0x80114000,large,sizeof(large));
                write_packet({{kMColorWriteEnable,0x01010101},{kMStencilFunc,0x202},{kMStencilWriteMask,0},{kMStencilPass,0x1e00}});
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("stencil masked color inside",backend.ReadPixel(32,32),{128,128,64,255});
                Expect("stencil masked color outside",backend.ReadPixel(4,4),{0,0,255,255});
                // Independent depth/stencil surfaces: selecting another
                // backing cannot inherit the original stencil mask.
                constexpr uint32_t depth2=0x20900;
                // The rotated color backing occupies 0x118000..0x11bfff.
                // Use a separate committed span for independent depth.
                bridge_mem.Commit(0x80120000,0x4000);
                bridge_mem.Write32(depth2,0x50000);bridge_mem.Write32(depth2+4,0x120000);
                bridge_mem.Write32(depth2+12,0x00012e21);bridge_mem.Write32(depth2+16,63|(63<<12)|(3<<24));
                // Exercise the live mirror path, rather than only the
                // standalone SetRenderTarget dispatcher.
                bridge_mem.Write32(device+0x1a04,surface);
                bridge_mem.Write32(device+0x1a08,depth2);
                write_packet({{0x0208,0x128},{0x020c,0x01000100},{0x0210,0x110000},{0x0214,0x120000}});
                bridge.SyncVulkanTargetMirrors(device);
                bridge.ValidateCapturedTargets();
                bridge_mem.Write32(depth2+8,1);
                bool locked_depth=false;
                try{bridge.SyncVulkanTargetMirrors(device);}catch(const std::logic_error&){locked_depth=true;}
                if(!locked_depth)throw std::runtime_error("Locked depth mirror accepted");
                bridge_mem.Write32(depth2+8,0);
                bridge_mem.Write32(depth2+16,31|(63<<12)|(3<<24));
                bool different_extent=false;
                try{bridge.SyncVulkanTargetMirrors(device);}catch(const std::logic_error&){different_extent=true;}
                if(!different_extent)throw std::runtime_error("Different depth extent accepted");
                bridge_mem.Write32(depth2+16,63|(63<<12)|(3<<24));
                bridge.SyncVulkanTargetMirrors(device);
                bool depth_uncleared=false;
                try{bridge.ReplayCapturedShaderDiagnostic(5,0,3);}catch(const std::logic_error&){depth_uncleared=true;}
                if(!depth_uncleared)throw std::runtime_error("New depth inherited original stencil validity");
                Expect("depth switch preserves color",backend.ReadPixel(32,32),{128,128,64,255});
                call("D3DDevice_Clear",{0,0,0xf3,0xff0000ff,std::bit_cast<uint32_t>(1.f),0});
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("independent empty stencil rejects",backend.ReadPixel(32,32),{0,0,255,255});
                bridge_mem.Write32(device+0x1a08,0);
                bridge.SyncVulkanTargetMirrors(device);
                if(bridge.Snapshot().zs.header)throw std::runtime_error("Null depth mirror not applied");
                bridge_mem.Write32(device+0x1a08,depth_surface);
                write_packet({{0x0214,0x11c000}});
                bridge.SyncVulkanTargetMirrors(device);
                bridge.ValidateCapturedTargets();
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("restored original stencil mask inside",backend.ReadPixel(32,32),{128,128,64,255});
                Expect("restored original stencil mask outside",backend.ReadPixel(4,4),{0,0,255,255});
                // Synchronize both parked and active depth/stencil images.
                // The stencil mask must survive the transfer and later draws.
                backend.Sync(0x80120000,4);
                if(bridge_mem.Read32(0x80120000)!=0xffffff00u)
                    throw std::runtime_error("Parked depth/stencil readback mismatch");
                backend.Sync(0x8011c000,64*64*4);
                if(bridge_mem.Read32(0x8011c000+(32*64+32)*4)!=0xffffff01u||
                   bridge_mem.Read32(0x8011c000+(4*64+4)*4)!=0xffffff00u)
                    throw std::runtime_error("Active depth/stencil readback mismatch");
                bool partial_depth_sync=false;
                try{backend.Sync(0x8011bffc,8);}catch(const std::logic_error&){partial_depth_sync=true;}
                if(!partial_depth_sync)throw std::runtime_error("Partial depth alias accepted");
                bridge_mem.Write32(0x80120000,0);
                bool cpu_depth_write=false;
                try{backend.Sync(0x80120000,4);}catch(const std::logic_error&){cpu_depth_write=true;}
                if(!cpu_depth_write)throw std::runtime_error("CPU depth write silently discarded");
                bridge_mem.Write32(0x80120000,0xffffff00u);
                // Nontrivial depth clear distinguishes 24-bit packing from
                // accidentally treating the depth-aspect bytes as Xbox data.
                call("D3DDevice_Clear",{0,0,1,0,std::bit_cast<uint32_t>(.5f),0});
                backend.Sync(0x8011c000,4);
                const auto middle=bridge_mem.Read32(0x8011c000+(32*64+32)*4);
                if((middle>>8)<0x7fffffu||(middle>>8)>0x800000u||(middle&255)!=1)
                    throw std::runtime_error("Depth conversion or stencil preservation mismatch");
                {
                    // After a depth readback, a CPU depth write is still
                    // caught: draws verify the mirror once per frame and the
                    // present verifies every mirror (RP6 8dd8d21: per-draw
                    // verification of the full depth cost up to ~14 ms/frame).
                    const uint32_t addr=0x8011c000u+(8*64+8)*4;const auto old=bridge_mem.Read32(addr);
                    bridge_mem.Write32(addr,old^0x100u);
                    bool caught=false;
                    try{backend.Present(bridge.Snapshot().rt);}catch(const std::logic_error&){caught=true;}
                    if(!caught)throw std::runtime_error("CPU depth write after readback not caught at present");
                    bridge_mem.Write32(addr,old);
                }
                call("D3DDevice_Clear",{0,0,1,0,std::bit_cast<uint32_t>(1.f),0});
                // Preserve the shared stencil on a color-only clear after
                // rotation, and restore old color on the next depth-only clear.
                bridge.Present(surface);
                bridge_mem.Write32(surface+4,0x118000);
                bridge.BindInitialTargets(surface,depth_surface);
                backend.BeginRotatedFrame(bridge.Snapshot().rt);
                call("D3DDevice_Clear",{0,0,0xf0,0xff0000ff,std::bit_cast<uint32_t>(1.f),0});
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("rotated color-only clear preserves stencil inside",backend.ReadPixel(32,32),{128,128,64,255});
                Expect("rotated color-only clear preserves stencil outside",backend.ReadPixel(4,4),{0,0,255,255});
                bridge.Present(surface);
                bridge_mem.Write32(surface+4,0x110000);
                bridge.BindInitialTargets(surface,depth_surface);
                backend.BeginRotatedFrame(bridge.Snapshot().rt);
                call("D3DDevice_Clear",{0,0,1,0,std::bit_cast<uint32_t>(1.f),0});
                Expect("rotated depth-only clear retains saved color",backend.ReadPixel(32,32),{128,128,64,255});
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("rotated depth-only clear preserves stencil",backend.ReadPixel(4,4),{0,0,255,255});
                bridge.Present(surface);
                bridge_mem.Write32(surface+4,0x118000);
                bridge.BindInitialTargets(surface,depth_surface);
                backend.BeginRotatedFrame(bridge.Snapshot().rt);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("rotated draw without clear retains stencil",backend.ReadPixel(32,32),{128,128,64,255});
                Expect("rotated draw without clear retains color",backend.ReadPixel(4,4),{0,0,255,255});
                bridge.Present(surface);
                bridge_mem.Write32(surface+4,0x110000);
                bridge.BindInitialTargets(surface,depth_surface);
                backend.BeginRotatedFrame(bridge.Snapshot().rt);
                backend.RestoreRotatedColor(bridge.Snapshot().rt);
                // Capture current render target to a pitched guest surface.
                // Copy a rectangle back into the active image, preserving
                // both untouched pixels and the previous stencil attachment.
                constexpr uint32_t copy_surface=0x20600,copy_rect=0x27400,copy_point=0x27420;
                bridge_mem.Write32(copy_surface,0x50000);bridge_mem.Write32(copy_surface+4,0x116000);
                bridge_mem.Write32(copy_surface+12,0x00011221);bridge_mem.Write32(copy_surface+16,63|(63<<12)|(3<<24));
                call("D3DDevice_CopyRects",{surface,0,0,copy_surface,0});
                if(bridge_mem.Read32(0x80116000+(32*64+32)*4)!=0xff808040||
                   bridge_mem.Read32(0x80116000)!=0xff0000ff)
                    throw std::runtime_error("Vulkan render target copy mismatch");
                uint32_t cr[4]={0,0,8,8},cp[2]={28,28};
                bridge_mem.Write(copy_rect,cr,sizeof(cr));bridge_mem.Write(copy_point,cp,sizeof(cp));
                call("D3DDevice_CopyRects",{copy_surface,copy_rect,1,surface,copy_point});
                Expect("copy into live framebuffer",backend.ReadPixel(32,32),{0,0,255,255});
                Expect("copy preserves nearby color",backend.ReadPixel(40,32),{128,128,64,255});
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("copy preserves stencil",backend.ReadPixel(32,32),{128,128,64,255});
                Expect("copy stencil outside",backend.ReadPixel(4,4),{0,0,255,255});
                // A complete independent copy must not read back the old
                // dirty framebuffer. Preserve guest visibility and stencil.
                call("D3DDevice_Clear",{0,0,0xf0,0xff445566,std::bit_cast<uint32_t>(1.f),0});
                call("D3DDevice_CopyRects",{copy_surface,0,0,surface,0});
                if(backend.PerfCounters().find("vk_copy_readbacks_avoided=1 ")==std::string::npos||
                   backend.PerfCounters().find("vk_copy_readback_bytes_avoided=16384 ")==std::string::npos)
                    throw std::runtime_error("Full overwrite performed obsolete color readback");
                if(bridge_mem.Read32(0x80110000+(32*64+32)*4)!=0xff808040||
                   bridge_mem.Read32(0x80110000)!=0xff0000ff)
                    throw std::runtime_error("Full overwrite guest visibility");
                Expect("full overwrite exact pixels",backend.ReadPixel(32,32),{128,128,64,255});
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("full overwrite preserves stencil",backend.ReadPixel(4,4),{0,0,255,255});
                // Overlap must read the original source even when writing
                // across its own rows, not cascade newly written pixels.
                bridge_mem.Write32(0x80116000,0xff010203);bridge_mem.Write32(0x80116004,0xff040506);
                uint32_t overlap_rect[4]={0,0,2,1},overlap_point[2]={1,0};
                bridge_mem.Write(copy_rect,overlap_rect,sizeof(overlap_rect));bridge_mem.Write(copy_point,overlap_point,sizeof(overlap_point));
                call("D3DDevice_CopyRects",{copy_surface,copy_rect,1,copy_surface,copy_point});
                if(bridge_mem.Read32(0x80116004)!=0xff010203||bridge_mem.Read32(0x80116008)!=0xff040506)
                    throw std::runtime_error("Overlapping Vulkan copy corrupted source");
                {
                    // A rejected copy names the surface facts (diagnostic text only).
                    bridge_mem.Write32(copy_surface+12,0x00011e21); // LIN_X8R8G8B8
                    std::string why;
                    try{call("D3DDevice_CopyRects",{surface,0,0,copy_surface,0});}
                    catch(const std::invalid_argument& e){why=e.what();}
                    std::printf("rejected copy: %s\n",why.c_str());
                    if(why.find("Unsupported Vulkan copy surface")==std::string::npos||
                       why.find("header=00020600")==std::string::npos||why.find("fmt=1E")==std::string::npos||
                       why.find("64x64")==std::string::npos)
                        throw std::runtime_error("Rejected copy lacks surface facts");
                    bridge_mem.Write32(copy_surface+12,0x00011221);
                }
                // Active render target as a 64x64 linear texture: GPU
                // snapshot must see newest color, not stale guest memory.
                auto feedback=bridge.Snapshot();
                feedback.rs[kRsStencilEnable]=0;
                feedback.textures={surface,0,0,0};
                feedback.ps=std::make_shared<gpu::PixelShader>();
                feedback.ps->def[8]=8;feedback.ps->def[9]=0x1800;
                feedback.rs[kRsPsTextureModes]=1;
                feedback.simple[kMColorWriteEnable/4]=0x01010101;
                feedback.tss[0][kTssMinFilter]=feedback.tss[0][kTssMagFilter]=1;
                feedback.tss[0][kTssAddressU]=feedback.tss[0][kTssAddressV]=3;
                const Vertex sample[]={{-.75f,-.75f,.5f,0xffffffff,32.5f,32.5f},
                    {.75f,-.75f,.5f,0xffffffff,32.5f,32.5f},{0,.75f,.5f,0xffffffff,32.5f,32.5f}};
                bridge_mem.Write(0x80114000,sample,sizeof(sample));
                // Exact full CopyRects can use GPU pixels while retaining the
                // original guest writeback; CPU edits must select the decoder.
                call("D3DDevice_Clear",{0,0,0xf0,0xff123456,std::bit_cast<uint32_t>(1.f),0});
                call("D3DDevice_CopyRects",{surface,0,0,copy_surface,0});
                feedback.textures[0]=copy_surface;
                backend.Draw(feedback,5,0,3,nullptr);
                Expect("shared CopyRects snapshot",backend.ReadPixel(32,32),{18,52,86,255});
                // Re-establish a full copy for the current generation, then
                // change the sampled pixel through the untracked CPU path.
                call("D3DDevice_CopyRects",{surface,0,0,copy_surface,0});
                bridge_mem.Write32(0x80116000+(32*64+32)*4,0xffa04020);
                backend.Draw(feedback,5,0,3,nullptr);
                Expect("CPU modification of copied surface",backend.ReadPixel(32,32),{160,64,32,255});
                if(backend.PerfCounters().find("vk_gpu_color_guest_mismatches=1")==std::string::npos)throw std::runtime_error("CPU modification not detected");
                if(backend.PerfCounters().find("vk_transient_decodes=1")==std::string::npos)throw std::runtime_error("Modified render copy polluted persistent cache");
                // Reuse the same stage image for another CPU-modified
                // dynamic color texture; keep the upload ordered with draws.
                auto deferred_upload_count=[&]{
                    const auto perf=backend.PerfCounters();
                    const std::string key="vk_transient_deferred_uploads=";
                    const auto at=perf.find(key);
                    if(at==std::string::npos)throw std::runtime_error("Missing transient upload counter");
                    return std::stoull(perf.substr(at+key.size()));
                };
                const auto deferred_before=deferred_upload_count();
                bridge_mem.Write32(0x80116000+(32*64+32)*4,0xff204080);
                backend.Draw(feedback,5,0,3,nullptr);
                Expect("second transient texture update",backend.ReadPixel(32,32),{32,64,128,255});
                if(deferred_upload_count()!=deferred_before+1)
                    throw std::runtime_error("Compatible transient upload not deferred");
                feedback.textures[0]=surface;
                call("D3DDevice_Clear",{0,0,0xf0,0xff123456,std::bit_cast<uint32_t>(1.f),0});
                backend.Draw(feedback,5,0,3,nullptr);
                Expect("render target GPU snapshot",backend.ReadPixel(32,32),{18,52,86,255});
                uint32_t source_rect[4]={30,30,34,34};bridge_mem.Write(rect,source_rect,sizeof(source_rect));
                call("D3DDevice_Clear",{1,rect,0xf0,0xffa04020,std::bit_cast<uint32_t>(1.f),0});
                backend.Draw(feedback,5,0,3,nullptr);
                Expect("refreshed target texture snapshot",backend.ReadPixel(32,40),{160,64,32,255});
                Expect("snapshot preserves outside",backend.ReadPixel(0,0),{18,52,86,255});
                // Sample the parked depth2 surface. Its depth was cleared to
                // 1, but guest RAM has never received that rendered value.
                auto shadow_feedback=feedback;
                shadow_feedback.textures[0]=depth2;shadow_feedback.vs_handle=0x10142;
                shadow_feedback.vs.reset();shadow_feedback.rs[kRsZEnable]=0;
                shadow_feedback.rs[kRsStencilEnable]=0;
                shadow_feedback.rs[kRsPsTextureModes]=2;
                shadow_feedback.rs[kRsShadowFunc]=0x204;
                struct ShadowVertex {float x,y,z;uint32_t color;float u,v,w;};
                const ShadowVertex shadow_mesh[]={{-.75f,-.75f,.5f,0xffffffff,32.5f,32.5f,8388608.f},
                    {.75f,-.75f,.5f,0xffffffff,32.5f,32.5f,8388608.f},{0,.75f,.5f,0xffffffff,32.5f,32.5f,8388608.f}};
                shadow_feedback.streams[0].stride=sizeof(ShadowVertex);
                bridge_mem.Write(0x80114000,shadow_mesh,sizeof(shadow_mesh));
                backend.Draw(shadow_feedback,5,0,3,nullptr);
                Expect("parked depth GPU snapshot",backend.ReadPixel(32,32),{255,255,255,255});
                shadow_feedback.rs[kRsShadowFunc]=0x201;
                backend.Draw(shadow_feedback,5,0,3,nullptr);
                Expect("parked depth reversed comparison",backend.ReadPixel(32,32),{0,0,0,0});
                // Switching back to an ordinary guest texture must invalidate
                // any CPU cache entries from before the GPU snapshot.
                feedback.textures[0]=tex0;
                const Vertex uv[]={{-.75f,-.75f,.5f,0xffffffff,.5f,.5f},
                    {.75f,-.75f,.5f,0xffffffff,.5f,.5f},{0,.75f,.5f,0xffffffff,.5f,.5f}};
                bridge_mem.Write(0x80114000,uv,sizeof(uv));
                backend.Draw(feedback,5,0,3,nullptr);
                Expect("ordinary texture after framebuffer snapshot",backend.ReadPixel(32,32),{255,128,64,255});
                // Real captured-combiner replay: fog alpha interpolates
                // texture color with the fog register (linear depth 0..1).
                auto fog=bridge.Snapshot();
                fog.rs[kRsStencilEnable]=0;fog.rs[kRsFogEnable]=1;
                fog.rs[kRsFogTableMode]=3;fog.rs[kRsFogStart]=std::bit_cast<uint32_t>(0.f);
                fog.rs[kRsFogEnd]=std::bit_cast<uint32_t>(1.f);
                fog.rs[kRsFogDensity]=std::bit_cast<uint32_t>(1.f);
                fog.rs[kRsFogColor]=0xff0000ff;
                bridge.AdoptLiveSetters(fog);
                write_packet({{kMPsFinalAbcd,0x13080300},{kMPsFinalEfgh,0x1800}});
                bridge.SyncFixedDiffuseShader(device,true);
                call("D3DDevice_Clear",{0,0,0xf0,0xff000000,std::bit_cast<uint32_t>(1.f),0});
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("captured linear fog combiner",backend.ReadPixel(32,32),{128,64,160,255});
                fog=bridge.Snapshot();fog.rs[kRsFogEnd]=std::bit_cast<uint32_t>(2.f);
                bridge.AdoptLiveSetters(fog);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("updated fog range",backend.ReadPixel(32,32),{191,96,112,255});
                fog=bridge.Snapshot();fog.rs[kRsFogEnable]=0;bridge.AdoptLiveSetters(fog);
                // 2x2 Morton-order texels: AR of stage zero (1,1) selects
                // yellow bottom-right; GB (.502,.251) selects green top-right.
                uint32_t lookup[4]={0xffff0000,0xff00ff00,0xff0000ff,0xffffff00};
                bridge_mem.Write(0x80115100,lookup,sizeof(lookup));
                write_packet({{0x1e70,1|(0xf<<5)},{kMPsFinalAbcd,9},{kMPsFinalEfgh,0x1900}});
                bridge.SyncFixedDiffuseShader(device,true);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("dependent AR texture lookup",backend.ReadPixel(32,32),{255,255,0,255});
                write_packet({{0x1e70,1|(0x10<<5)}});
                bridge.SyncFixedDiffuseShader(device,true);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("dependent GB texture lookup",backend.ReadPixel(32,32),{0,255,0,255});
                write_packet({{0x1e70,0xf|(1<<5)}});
                bool invalid_dep=false;
                try{bridge.SyncFixedDiffuseShader(device,true);}catch(const std::logic_error&){invalid_dep=true;}
                if(!invalid_dep)throw std::runtime_error("Dependent stage zero silently accepted");
                const Vertex bump_uv[]={{-.75f,-.75f,.5f,0xffffffff,.25f,.25f},
                    {.75f,-.75f,.5f,0xffffffff,.25f,.25f},{0,.75f,.5f,0xffffffff,.25f,.25f}};
                bridge_mem.Write(0x80114000,bump_uv,sizeof(bump_uv));
                write_packet({{0x1e70,1|(6<<5)}});
                bool missing_bump=false;
                try{bridge.SyncFixedDiffuseShader(device,true);}catch(const std::logic_error&){missing_bump=true;}
                if(!missing_bump)throw std::runtime_error("Incomplete bump matrix accepted");
                write_packet({{0x1b68,0},{0x1b6c,0},{0x1b70,0},{0x1b74,0}});
                bridge.SyncFixedDiffuseShader(device,true);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("zero bump offset",backend.ReadPixel(32,32),{255,0,0,255});
                write_packet({{0x1b68,std::bit_cast<uint32_t>(1.f)}});
                bridge.SyncFixedDiffuseShader(device,true);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("bump offset changes sampled texel",backend.ReadPixel(32,32),{0,255,0,255});
                write_packet({{0x1e70,1|(7<<5)},{0x1b78,std::bit_cast<uint32_t>(.5f)},{0x1b7c,0}});
                bridge.SyncFixedDiffuseShader(device,true);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3);
                Expect("bump luminance modulates color",backend.ReadPixel(32,32),{0,128,0,128});
                // Exercise actual bridge replay of converted primitives,
                // rather than only the standalone geometry assembler.
                write_packet({{0x1e70,0x21},{kMPsFinalAbcd,8},{kMPsFinalEfgh,0x1800}});
                bridge.SyncFixedDiffuseShader(device,true);
                const Vertex corners[]={{-.75f,-.75f,.5f,0xffffffff,.25f,.25f},
                    {.75f,-.75f,.5f,0xffffffff,.25f,.25f},{.75f,.75f,.5f,0xffffffff,.25f,.25f},
                    {-.75f,.75f,.5f,0xffffffff,.25f,.25f}};
                bridge_mem.Write(0x80114000,corners,sizeof(corners));
                for(unsigned prim:{7u,8u,10u}){
                    call("D3DDevice_Clear",{0,0,0xf0,0xff000000,std::bit_cast<uint32_t>(1.f),0});
                    bridge.ReplayCapturedShaderDiagnostic(prim,0,4);
                    Expect("captured fan/quad/polygon interior",backend.ReadPixel(40,20),{255,128,64,255});
                    Expect("captured primitive outside",backend.ReadPixel(2,2),{0,0,0,255});
                }
                const Vertex strip[]={corners[0],corners[1],corners[3],corners[2]};
                bridge_mem.Write(0x80114000,strip,sizeof(strip));
                call("D3DDevice_Clear",{0,0,0xf0,0xff000000,std::bit_cast<uint32_t>(1.f),0});
                bridge.ReplayCapturedShaderDiagnostic(9,0,4);
                Expect("captured quad strip",backend.ReadPixel(40,20),{255,128,64,255});
                bool malformed=false;
                try{bridge.ReplayCapturedShaderDiagnostic(8,0,3);}catch(const std::logic_error&){malformed=true;}
                if(!malformed)throw std::runtime_error("Incomplete quad accepted");
                // Pretransformed XYZRHW declaration uses screen positions
                // rather than the fixed world/view/projection transform.
                struct ScreenVertex{float x,y,z,rhw;uint32_t color;float u,v;};
                const ScreenVertex hud[]={{8,56,.5f,1,0xffffffff,.25f,.25f},
                    {56,56,.5f,1,0xffffffff,.25f,.25f},{56,8,.5f,1,0xffffffff,.25f,.25f},
                    {8,8,.5f,1,0xffffffff,.25f,.25f}};
                gpu::VertexShader screen_layout;gpu::FvfInputs(0x144,screen_layout);
                for(unsigned k=0;k<16;++k)if(screen_layout.inputs[k].stream>=0){
                    auto at=decl+0x14+16*k;auto in=screen_layout.inputs[k];
                    bridge_mem.Write32(at,uint32_t(in.stream));bridge_mem.Write32(at+4,in.offset);bridge_mem.Write32(at+8,in.type);
                }
                bridge_mem.Write(0x80114000,hud,sizeof(hud));
                call("D3DDevice_SetStreamSource",{0,buffer,sizeof(ScreenVertex)});
                if(bridge.SyncFixedDiffuseShader(device,true)!=0x144)throw std::runtime_error("XYZRHW capture mismatch");
                call("D3DDevice_Clear",{0,0,0xf0,0xff000000,std::bit_cast<uint32_t>(1.f),0});
                bridge.ReplayCapturedShaderDiagnostic(8,0,4);
                Expect("captured screen-space HUD quad",backend.ReadPixel(32,32),{255,128,64,255});
                Expect("captured HUD outside",backend.ReadPixel(2,2),{0,0,0,255});
                // Same real device declaration and texture bindings, but no
                // pixel program. Exercise the new Vulkan live fixed profile.
                bridge_mem.Write32(device+0x784,0);
                uint32_t fixed_second[4]={0xff204080,0xff204080,0xff204080,0xff204080};
                bridge_mem.Write(0x80115100,fixed_second,sizeof(fixed_second));
                auto fixed_state=bridge.Snapshot();
                fixed_state.rs[kRsFogEnable]=0;fixed_state.rs[kRsRangeFogEnable]=0;
                for(unsigned st=0;st<2;++st){
                    auto& t=fixed_state.tss[st];t[kTssColorOp]=t[kTssAlphaOp]=4;
                    t[kTssColorArg1]=t[kTssAlphaArg1]=st?1:0;
                    t[kTssColorArg2]=t[kTssAlphaArg2]=2;t[kTssResultArg]=1;
                    t[kTssColorSign]=t[kTssColorKeyOp]=t[kTssAlphaKill]=0;
                }
                for(unsigned st=2;st<4;++st)fixed_state.tss[st][kTssColorOp]=fixed_state.tss[st][kTssAlphaOp]=1;
                bridge.AdoptLiveSetters(fixed_state);
                if(bridge.SyncFixedDiffuseShader(device,true)!=0x144)throw std::runtime_error("Fixed multi-stage capture mismatch");
                call("D3DDevice_Clear",{0,0,0xf0,0xff000000,std::bit_cast<uint32_t>(1.f),0});
                bridge.ReplayCapturedShaderDiagnostic(8,0,4,0,true);
                Expect("fixed two-stage live HUD",backend.ReadPixel(32,32),{32,32,32,255});
                // Actual raw visibility commands, with counted HUD draws
                // and an uncounted draw. Use a separate checked report span.
                constexpr uint32_t report_va=0x80115f00,report_method=0x01115f00;
                bridge_mem.Write32(report_va+12,0xffffffff);
                write_packet({{kMClearReport,1},{kMCountEnable,1}});
                bridge.ReplayCapturedShaderDiagnostic(8,0,4,0,true);
                write_packet({{kMGetReport,report_method}});
                auto visible=bridge_mem.Read32(report_va+8);
                if(!visible||visible>64*64||bridge_mem.Read32(report_va+12))
                    throw std::runtime_error("Invalid precise visibility count");
                write_packet({{kMCountEnable,0}});
                bridge.ReplayCapturedShaderDiagnostic(8,0,4,0,true);
                write_packet({{kMGetReport,report_method}});
                if(bridge_mem.Read32(report_va+8)!=visible)
                    throw std::runtime_error("Disabled visibility count changed");
                write_packet({{kMCountEnable,1}});
                bridge.ReplayCapturedShaderDiagnostic(8,0,4,0,true);
                write_packet({{kMGetReport,report_method},{kMClearReport,1}});
                if(bridge_mem.Read32(report_va+8)!=2*visible)
                    throw std::runtime_error("Visibility count did not accumulate");
                write_packet({{kMGetReport,report_method},{kMCountEnable,0}});
                if(bridge_mem.Read32(report_va+8)||bridge_mem.Read32(report_va+12))
                    throw std::runtime_error("Visibility clear did not reset count");
                bool invalid_report=false;
                try{write_packet({{kMGetReport,report_method+1}});}
                catch(const std::logic_error&){invalid_report=true;}
                if(!invalid_report)throw std::runtime_error("Unaligned visibility report accepted");
                // Physical RP6 draw had stage 0 active, stage 1 disabled,
                // and stale stage 2 MODULATE. Ignore later stages and their
                // resources without mutating the guest's latent setters.
                const auto two_stage=bridge.Snapshot();
                fixed_state=two_stage;
                fixed_state.tss[1][kTssColorOp]=fixed_state.tss[1][kTssAlphaOp]=1;
                bridge.AdoptLiveSetters(fixed_state);
                call("D3DDevice_Clear",{0,0,0xf0,0xff000000,std::bit_cast<uint32_t>(1.f),0});
                bridge.ReplayCapturedShaderDiagnostic(8,0,4,0,true);
                const auto stage_zero=backend.ReadPixel(32,32);
                fixed_state.tss[2][kTssColorOp]=fixed_state.tss[2][kTssAlphaOp]=4;
                fixed_state.tss[2][kTssTexCoordIndex]=3;
                bridge.AdoptLiveSetters(fixed_state);
                // AdoptLiveSetters only transfers render/texture-stage setters.
                // Bind the resource through the real D3D bridge entry point.
                call("D3DDevice_SetTexture",{2,tex0});
                // Exact new RP6 attribute and reflection words, in an inactive
                // stage. They must not change the fixed cascade's pixels.
                write_packet({{0x196c,0xff000000},{0x03e0,0x8512},{0x03e4,0x8512},{0x03e8,0x8512}});
                const auto latent=bridge.Snapshot();
                if(latent.textures[2]!=tex0||latent.tss[2][kTssTexCoordIndex]!=3)
                    throw std::runtime_error("Inactive stage fixture was not installed");
                call("D3DDevice_Clear",{0,0,0xf0,0xff000000,std::bit_cast<uint32_t>(1.f),0});
                bridge.ReplayCapturedShaderDiagnostic(8,0,4,0,true);
                Expect("disabled fixed stage terminates cascade",backend.ReadPixel(32,32),
                       {stage_zero[0],stage_zero[1],stage_zero[2],stage_zero[3]});
                if(bridge.Snapshot().tss!=latent.tss||bridge.Snapshot().textures!=latent.textures)
                    throw std::runtime_error("Fixed replay mutated latent guest state");
                // Active reflection on a pretransformed HUD is not supported.
                write_packet({{0x03c0,0x8512},{0x03c4,0x8512},{0x03c8,0x8512}});
                bool invalid_reflection=false;
                try{bridge.ReplayCapturedShaderDiagnostic(8,0,4,0,true);}catch(const std::logic_error&){invalid_reflection=true;}
                if(!invalid_reflection)throw std::runtime_error("Pretransformed reflection silently accepted");
                write_packet({{0x03c0,0},{0x03c4,0},{0x03c8,0},{0x03e0,0},{0x03e4,0},{0x03e8,0}});
                call("D3DDevice_SetTexture",{2,two_stage.textures[2]});
                // Real change of combiner, not a shader-specific replay.
                fixed_state=two_stage;fixed_state.tss[1][kTssColorOp]=7;
                bridge.AdoptLiveSetters(fixed_state);
                bridge.ReplayCapturedShaderDiagnostic(8,0,4,0,true);
                Expect("fixed additive material stage",backend.ReadPixel(32,32),{255,192,192,255});
                fixed_state=bridge.Snapshot();fixed_state.tss[1][kTssColorOp]=17;
                bridge.AdoptLiveSetters(fixed_state);
                bool unsupported_fixed=false;
                try{bridge.ReplayCapturedShaderDiagnostic(8,0,4,0,true);}catch(const std::logic_error&){unsupported_fixed=true;}
                if(!unsupported_fixed)throw std::runtime_error("Unknown fixed operation silently accepted");
                fixed_state.tss[1][kTssColorOp]=4;bridge.AdoptLiveSetters(fixed_state);
                bool legacy_rejected=false;
                try{bridge.ReplayCapturedShaderDiagnostic(8,0,4);}catch(const std::logic_error&){legacy_rejected=true;}
                if(!legacy_rejected)throw std::runtime_error("Fixed extension enabled without opt-in");
                // Switch between two independent 64x64 guest color
                // surfaces using the same depth attachment. The first
                // switch flushes the main target, the second restores it.
                call("D3DDevice_SetRenderTarget",{copy_surface,depth_surface});
                // The original SetRenderTarget emits these NV097 words
                // as well as updating device mirrors. Test both halves.
                write_packet({{0x0208,0x128},{0x020c,0x01000100},{0x0210,0x116000}});
                write_packet({{0x0214,0x11c000}});
                bridge.ValidateCapturedTargets();
                call("D3DDevice_Clear",{0,0,0xf0,0xff102030,std::bit_cast<uint32_t>(1.f),0});
                Expect("secondary target clear",backend.ReadPixel(32,32),{16,32,48,255});
                if(bridge_mem.Read32(0x80110000+(32*64+32)*4)!=0xffffc0c0)
                    throw std::runtime_error("Main target not stored on switch");
                call("D3DDevice_SetRenderTarget",{surface,depth_surface});
                write_packet({{0x0210,0x116000}});
                bool stale_offset=false;
                try{bridge.ValidateCapturedTargets();}catch(const std::logic_error&){stale_offset=true;}
                if(!stale_offset)throw std::runtime_error("Stale raw surface address accepted");
                write_packet({{0x0210,0x110000},{0x020c,0x01000200}});
                bool wrong_pitch=false;
                try{bridge.ValidateCapturedTargets();}catch(const std::logic_error&){wrong_pitch=true;}
                if(!wrong_pitch)throw std::runtime_error("Wrong raw surface pitch accepted");
                write_packet({{0x020c,0x01000100}});
                bridge.ValidateCapturedTargets();
                bool bad_surface_format=false;
                try{write_packet({{0x0208,0x1128}});}catch(const std::logic_error&){bad_surface_format=true;}
                if(!bad_surface_format)throw std::runtime_error("Multisampled surface silently accepted");
                backend.ReadbackColor(bridge.Snapshot().rt);
                Expect("main target restored",backend.ReadPixel(32,32),{255,192,192,255});
                if(bridge_mem.Read32(0x80116000)!=0xff102030)
                    throw std::runtime_error("Secondary target not stored on switch");
                call("D3DDevice_SetRenderTarget",{copy_surface,depth_surface});
                uint32_t small_rect[4]={30,30,34,34};bridge_mem.Write(rect,small_rect,sizeof(small_rect));
                call("D3DDevice_Clear",{1,rect,0xf0,0xff00ff00,std::bit_cast<uint32_t>(1.f),0});
                Expect("secondary restored for partial clear",backend.ReadPixel(32,32),{0,255,0,255});
                Expect("secondary outside retained",backend.ReadPixel(0,0),{16,32,48,255});
                // Reject a partially overlapping color backing before
                // corrupting the previously valid active target.
                constexpr uint32_t alias_surface=0x20700;
                bridge_mem.Write32(alias_surface,0x50000);bridge_mem.Write32(alias_surface+4,0x116100);
                bridge_mem.Write32(alias_surface+12,0x00011221);bridge_mem.Write32(alias_surface+16,63|(63<<12)|(3<<24));
                call("D3DDevice_SetRenderTarget",{alias_surface,depth_surface});
                bool rejected_alias=false;
                try{backend.ReadbackColor(bridge.Snapshot().rt);}catch(const std::logic_error&){rejected_alias=true;}
                if(!rejected_alias)throw std::runtime_error("Partial color target alias accepted");
                Expect("active target unchanged after rejected alias",backend.ReadPixel(32,32),{0,255,0,255});
                // Separate UV sets in the original fixed vertex declaration.
                // Both stage bindings are real guest resources, not fixtures.
                call("D3DDevice_SetRenderTarget",{surface,depth_surface});
                struct TwoUV{float x,y,z;uint32_t color;float u0,v0,u1,v1;};
                const TwoUV mesh[]={{-.75f,-.75f,.5f,0xffffffff,.25f,.25f,.75f,.25f},
                    {.75f,-.75f,.5f,0xffffffff,.25f,.25f,.75f,.25f},
                    {0,.75f,.5f,0xffffffff,.25f,.25f,.75f,.25f}};
                gpu::VertexShader multi_layout;gpu::FvfInputs(0x242,multi_layout);
                for(unsigned k=0;k<16;++k){
                    auto at=decl+0x14+16*k;auto in=multi_layout.inputs[k];
                    for(unsigned j=0;j<4;++j)bridge_mem.Write32(at+4*j,0);
                    if(in.stream>=0){
                        bridge_mem.Write32(at,uint32_t(in.stream));bridge_mem.Write32(at+4,in.offset);bridge_mem.Write32(at+8,in.type);
                    }
                }
                bridge_mem.Write(0x80114000,mesh,sizeof(mesh));
                call("D3DDevice_SetStreamSource",{0,buffer,sizeof(TwoUV)});
                uint32_t different_uv[4]={0xffff0000,0xff00ff00,0xff0000ff,0xffffff00};
                bridge_mem.Write(0x80115100,different_uv,sizeof(different_uv));
                auto multi_state=bridge.Snapshot();
                multi_state.tss[1][kTssTexCoordIndex]=1;
                multi_state.tss[1][kTssColorOp]=4;
                bridge.AdoptLiveSetters(multi_state);
                gpu::Assembled prepared;
                if(bridge.SyncFixedDiffuseShader(device,true)!=0x242||
                   bridge.VerifyGuestGeometry(5,0,3,0,&prepared)!=3)
                    throw std::runtime_error("Multi UV declaration capture failed");
                call("D3DDevice_Clear",{0,0,0xf0,0xff000000,std::bit_cast<uint32_t>(1.f),0});
                bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true,&prepared);
                Expect("independent second UV set",backend.ReadPixel(32,32),{0,128,0,255});
                multi_state=bridge.Snapshot();multi_state.tss[1][kTssTexCoordIndex]=0;
                bridge.AdoptLiveSetters(multi_state);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true);
                Expect("select first UV set",backend.ReadPixel(32,32),{255,0,0,255});
                // RP6: FVF-tagged XYZ, packed normal, diffuse, two UVs.
                // This must retain the original 36-byte layout, not float3 normals.
                struct PackedTwoUV{float x,y,z;uint32_t normal,color;float u0,v0,u1,v1;};
                static_assert(sizeof(PackedTwoUV)==36);
                const PackedTwoUV packed_mesh[]={
                    {-.75f,-.75f,.5f,0x7fc00000u,0xffffffff,.25f,.25f,.75f,.25f},
                    {.75f,-.75f,.5f,0x7fc00000u,0xffffffff,.25f,.25f,.75f,.25f},
                    {0,.75f,.5f,0x7fc00000u,0xffffffff,.25f,.25f,.75f,.25f}};
                auto put_slot=[&](unsigned k,unsigned offset,unsigned type){
                    auto at=decl+0x14+16*k;
                    bridge_mem.Write32(at,0);bridge_mem.Write32(at+4,offset);
                    bridge_mem.Write32(at+8,type);bridge_mem.Write32(at+12,0);
                };
                put_slot(2,12,0x16);put_slot(3,16,0x40);
                put_slot(9,20,0x22);put_slot(10,28,0x22);
                bridge_mem.Write32(decl+4,0x400);
                bridge_mem.Write(0x80114000,packed_mesh,sizeof(packed_mesh));
                call("D3DDevice_SetStreamSource",{0,buffer,sizeof(PackedTwoUV)});
                if(bridge.SyncFixedDiffuseShader(device,true)!=(decl|1u)||
                   bridge.VerifyGuestGeometry(5,0,3,0)!=3)
                    throw std::runtime_error("FVF-tagged packed normal dual UV capture failed");
                auto captured_packed=bridge.Snapshot().vs;
                if(!captured_packed||captured_packed->inputs[2].type!=0x16||
                   captured_packed->inputs[10].offset!=28||captured_packed->stream_stride[0]!=36)
                    throw std::runtime_error("Packed normal declaration not preserved");
                call("D3DDevice_SetStreamSource",{0,buffer,32});
                bool short_packed=false;
                try{bridge.SyncFixedDiffuseShader(device,true);}catch(const std::logic_error&){short_packed=true;}
                if(!short_packed)throw std::runtime_error("Out-of-stride packed FVF accepted");
                put_slot(2,0,0);put_slot(3,12,0x40);
                put_slot(9,16,0x22);put_slot(10,24,0x22);
                bridge_mem.Write(0x80114000,mesh,sizeof(mesh));
                call("D3DDevice_SetStreamSource",{0,buffer,sizeof(TwoUV)});
                // Same mesh expressed as a custom fixed declaration, not
                // an FVF or the single previously observed packed layout.
                bridge_mem.Write32(decl+4,0);
                if(bridge.SyncFixedDiffuseShader(device,true)!=(decl|1u)||
                   bridge.VerifyGuestGeometry(5,0,3,0)!=3)
                    throw std::runtime_error("Custom fixed declaration capture failed");
                bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true);
                Expect("custom fixed declaration pixels",backend.ReadPixel(32,32),{255,0,0,255});
                // Split the second UV into its own stream, with checked
                // guest allocation and offset. Both UV sets remain live.
                constexpr uint32_t second_vb=0x20a00;
                bridge_mem.Write32(second_vb,0x10000);
                bridge_mem.Write32(second_vb+4,0x114800);
                bridge_mem.Write32(second_vb+8,0);
                const float second_uv[]={.75f,.25f,.75f,.25f,.75f,.25f};
                bridge_mem.Write(0x80114800,second_uv,sizeof(second_uv));
                call("D3DDevice_SetStreamSource",{1,second_vb,8});
                bridge_mem.Write32(decl+0x14+16*10,1);
                bridge_mem.Write32(decl+0x14+16*10+4,0);
                multi_state=bridge.Snapshot();multi_state.tss[1][kTssTexCoordIndex]=1;
                bridge.AdoptLiveSetters(multi_state);
                bridge.SyncFixedDiffuseShader(device,true);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true);
                Expect("custom split-stream UV",backend.ReadPixel(32,32),{0,128,0,255});
                bridge_mem.Write32(decl+0x14+16*10+4,4);
                bool bad_custom=false;
                try{bridge.SyncFixedDiffuseShader(device,true);}catch(const std::logic_error&){bad_custom=true;}
                if(!bad_custom)throw std::runtime_error("Out-of-stride custom input accepted");
                bridge_mem.Write32(decl+0x14+16*10,0);
                bridge_mem.Write32(decl+0x14+16*10+4,24);
                bridge_mem.Write32(decl+4,0x400);
                call("D3DDevice_SetStreamSource",{1,0,0});
                multi_state=bridge.Snapshot();multi_state.tss[1][kTssTexCoordIndex]=0;
                bridge.AdoptLiveSetters(multi_state);
                // Xbox 2-component coordinate expands to (u,v,1,0);
                // the third row moves u from .25 to .75, changing texel.
                const float texture_matrix[16]={1,0,0,0,0,1,0,0,.5f,0,1,0,0,0,0,1};
                bridge_mem.Write(device+0xc60+3*64,texture_matrix,sizeof(texture_matrix));
                multi_state=bridge.Snapshot();multi_state.tss[1][kTssTextureTransformFlags]=2;
                bridge.AdoptLiveSetters(multi_state);
                bridge.SyncFixedDiffuseShader(device,true);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true);
                Expect("live texture matrix translated UV",backend.ReadPixel(32,32),{0,128,0,255});
                multi_state=bridge.Snapshot();multi_state.tss[1][kTssTextureTransformFlags]=0x102;
                bridge.AdoptLiveSetters(multi_state);
                bool invalid_projection=false;
                try{bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true);}catch(const std::logic_error&){invalid_projection=true;}
                if(!invalid_projection)throw std::runtime_error("Unsupported one-dimensional projected coordinates accepted");
                multi_state=bridge.Snapshot();multi_state.tss[1][kTssTextureTransformFlags]=0;
                multi_state.tss[1][kTssTexCoordIndex]=2;
                bridge.AdoptLiveSetters(multi_state);
                bool missing_uv=false;
                try{bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true);}catch(const std::logic_error&){missing_uv=true;}
                if(!missing_uv)throw std::runtime_error("Undeclared UV set accepted");
                // Reuse the live dual-UV draw with a P8 second stage.
                // Palette changes must reach the actual sampled Vulkan image.
                constexpr uint32_t palette_header=0x20800,palette_phys=0x115400;
                bridge_mem.Write32(palette_header,0x30001);
                bridge_mem.Write32(palette_header+4,palette_phys);
                bridge_mem.Write32(palette_header+8,0);
                bridge_mem.Write32(device+0xf9c,palette_header);
                bridge_mem.Write32(tex1+12,0x01110b29);
                const uint8_t p8_indices[]={1,1,1,1};
                bridge_mem.Write(0x80115100,p8_indices,sizeof(p8_indices));
                std::array<uint32_t,256> live_palette{};live_palette[1]=0xff00ff00;
                bridge_mem.Write(0x80000000u|palette_phys,live_palette.data(),sizeof(live_palette));
                write_packet({{0x1b44,0x01110b29},{0x1b60,palette_phys}});
                multi_state=bridge.Snapshot();multi_state.tss[1][kTssTexCoordIndex]=1;
                bridge.AdoptLiveSetters(multi_state);
                bridge.SyncFixedDiffuseShader(device,true);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true);
                Expect("live P8 palette sample",backend.ReadPixel(32,32),{0,128,0,255});
                live_palette[1]=0xff0000ff;
                bridge_mem.Write(0x80000000u|palette_phys,live_palette.data(),sizeof(live_palette));
                bridge.SyncFixedDiffuseShader(device,true);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true);
                Expect("live P8 palette mutation",backend.ReadPixel(32,32),{0,0,64,255});
                write_packet({{0x1b60,palette_phys|4}});
                bool short_palette=false;
                try{bridge.SyncFixedDiffuseShader(device,true);}catch(const std::logic_error&){short_palette=true;}
                if(!short_palette)throw std::runtime_error("Unimplemented short palette accepted");
                write_packet({{0x1b60,palette_phys+64}});
                bool wrong_palette=false;
                try{bridge.SyncFixedDiffuseShader(device,true);}catch(const std::logic_error&){wrong_palette=true;}
                if(!wrong_palette)throw std::runtime_error("Mismatched raw palette accepted");
                bridge_mem.Write32(device+0xf9c,0);
                bridge_mem.Write32(tex1+12,0x01110629);
                bridge_mem.Write(0x80115100,different_uv,sizeof(different_uv));
                write_packet({{0x1b44,0x01110629}});
                // Check every admitted count and position type with live
                // textures bound, including even counts that lack bit 8.
                for(uint32_t uv_count=1;uv_count<=4;++uv_count){
                    for(uint32_t pos:{2u,4u}){
                        const uint32_t candidate=0x40u|pos|(uv_count<<8);
                        gpu::VertexShader layout;gpu::FvfInputs(candidate,layout);
                        for(unsigned k=0;k<16;++k){
                            auto at=decl+0x14+16*k;const auto in=layout.inputs[k];
                            for(unsigned j=0;j<4;++j)bridge_mem.Write32(at+4*j,0);
                            if(in.stream>=0){
                                bridge_mem.Write32(at,uint32_t(in.stream));
                                bridge_mem.Write32(at+4,in.offset);
                                bridge_mem.Write32(at+8,in.type);
                            }
                        }
                        std::vector<uint8_t> verts(3*layout.stream_stride[0],0);
                        bridge_mem.Write(0x80114000,verts.data(),verts.size());
                        call("D3DDevice_SetStreamSource",{0,buffer,layout.stream_stride[0]});
                        if(bridge.SyncFixedDiffuseShader(device,true)!=candidate||
                           bridge.VerifyGuestGeometry(5,0,3,0)!=3)
                            throw std::runtime_error("Textured FVF count regression");
                        if(uv_count>1){
                            bool legacy=false;
                            try{bridge.SyncFixedDiffuseShader(device,false);}catch(const std::logic_error&){legacy=true;}
                            if(!legacy)throw std::runtime_error("Multi-UV capture enabled on legacy path");
                        }
                    }
                }
                // Broaden exact FVF capture beyond diffuse-only layouts.
                // Check normal-only, position-only, specular and no-diffuse UV.
                for(uint32_t candidate:{0x2u,0x12u,0x82u,0x112u,0x182u,0x204u}){
                    gpu::VertexShader layout;gpu::FvfInputs(candidate,layout);
                    for(unsigned k=0;k<16;++k){
                        auto at=decl+0x14+16*k;const auto in=layout.inputs[k];
                        for(unsigned j=0;j<4;++j)bridge_mem.Write32(at+4*j,0);
                        if(in.stream>=0){
                            bridge_mem.Write32(at,uint32_t(in.stream));
                            bridge_mem.Write32(at+4,in.offset);bridge_mem.Write32(at+8,in.type);
                        }
                    }
                    std::vector<uint8_t> verts(3*layout.stream_stride[0],0);
                    bridge_mem.Write(0x80114000,verts.data(),verts.size());
                    call("D3DDevice_SetStreamSource",{0,buffer,layout.stream_stride[0]});
                    if(bridge.SyncFixedDiffuseShader(device,true)!=candidate||
                       bridge.VerifyGuestGeometry(5,0,3,0)!=3)
                        throw std::runtime_error("Extended exact FVF capture failed");
                    bool legacy=false;
                    try{bridge.SyncFixedDiffuseShader(device,false);}catch(const std::logic_error&){legacy=true;}
                    if(!legacy)throw std::runtime_error("Extended FVF enabled on legacy path");
                }
                // Position-only unlit mesh with no texture: shared fixed
                // shader supplies its defined default diffuse (white).
                bridge_mem.Write32(device+0x784,0);
                for(unsigned st=0;st<4;++st)bridge_mem.Write32(device+0xf88+4*st,0);
                auto bare=bridge.Snapshot();bare.rs.fill(0);
                for(auto& stage:bare.tss){stage.fill(0);stage[kTssColorOp]=stage[kTssAlphaOp]=1;}
                bare.simple[kMColorWriteEnable/4]=0x01010101;
                bare.simple[kMBlendEnable/4]=0;
                bridge.AdoptLiveSetters(bare);
                for(unsigned k=0;k<16;++k)
                    for(unsigned j=0;j<4;++j)bridge_mem.Write32(decl+0x14+16*k+4*j,0);
                bridge_mem.Write32(decl+0x14+8,0x32);
                const float bare_positions[]={-.75f,-.75f,.5f,.75f,-.75f,.5f,0,.75f,.5f};
                bridge_mem.Write(0x80114000,bare_positions,sizeof(bare_positions));
                call("D3DDevice_SetStreamSource",{0,buffer,12});
                const uint16_t bare_indices[]={0,1,2};
                bridge_mem.Write(0x80115e00,bare_indices,sizeof(bare_indices));
                bridge_mem.Write32(device+0x1c,0);
                if(bridge.SyncFixedDiffuseShader(device,true)!=2||
                   bridge.VerifyGuestGeometry(5,0,3,0x80115e00)!=3)
                    throw std::runtime_error("Position-only indexed geometry capture failed");
                call("D3DDevice_Clear",{0,0,0xf0,0xff000000,std::bit_cast<uint32_t>(1.f),0});
                bridge.ReplayCapturedShaderDiagnostic(5,0,3,0x80115e00,true);
                Expect("position-only indexed fixed geometry",backend.ReadPixel(32,32),{255,255,255,255});
                bridge_mem.Write32(decl+0x14+4,4);
                bool bad_bare=false;
                try{bridge.SyncFixedDiffuseShader(device,true);}catch(const std::logic_error&){bad_bare=true;}
                if(!bad_bare)throw std::runtime_error("Malformed position-only FVF accepted");
                // Replay actual NV097 SET_VERTEX_DATA4UB v11 with a
                // program reading it as diffuse color and no v11 stream.
                bridge_mem.Write32(decl+4,0x10);
                bridge_mem.Write32(decl+8,2);bridge_mem.Write32(decl+12,2);
                for(unsigned k=0;k<16;++k)
                    for(unsigned j=0;j<4;++j)bridge_mem.Write32(decl+0x14+16*k+4*j,0);
                bridge_mem.Write32(decl+0x14+8,0x42);
                bridge_mem.Write32(device+0x784,0);
                for(unsigned st=0;st<4;++st)bridge_mem.Write32(device+0xf88+4*st,0);
                auto current_state=bridge.Snapshot();current_state.rs.fill(0);
                for(auto& stage:current_state.tss){stage.fill(0);stage[kTssColorOp]=stage[kTssAlphaOp]=1;}
                current_state.simple[kMColorWriteEnable/4]=0x01010101;
                current_state.simple[kMBlendEnable/4]=0;
                bridge.AdoptLiveSetters(current_state);
                const float positions[3][4]={{8,56,8388608.f,1},{56,56,8388608.f,1},{32,8,8388608.f,1}};
                bridge_mem.Write(0x80114000,positions,sizeof(positions));
                call("D3DDevice_SetStreamSource",{0,buffer,16});
                write_packet({{0x1e94,2},{0x1e9c,0},{0x1ea0,0},
                    {0xb00,0},{0xb04,(1u<<21)|0x1b},{0xb08,2u<<26},{0xb0c,0xf800},
                    {0xb10,0},{0xb14,(1u<<21)|(11u<<9)|0x1b},{0xb18,2u<<26},{0xb1c,0xf819},
                    {0x196c,0xff20a040}});
                bridge.SyncFixedDiffuseShader(device,true);
                gpu::Assembled current_prepared;
                bridge.VerifyGuestGeometry(5,0,3,0,&current_prepared);
                if(current_prepared.regs&(1u<<11))throw std::runtime_error("Unexpected v11 stream in fixture");
                call("D3DDevice_Clear",{0,0,0xf0,0xff000000,std::bit_cast<uint32_t>(1.f),0});
                bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true,&current_prepared);
                Expect("latched v11 diffuse from raw bytes",backend.ReadPixel(32,32),{64,160,32,255});
                write_packet({{0x196c,0xff804020}});
                bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true);
                Expect("updated latched v11 without stream",backend.ReadPixel(32,32),{32,64,128,255});
                if(current_prepared.regs&(1u<<11))throw std::runtime_error("Latched input mutated prepared geometry");
                // c[-38] maps to NV2A slot 58. The actual constant data
                // must survive target mirror sync and live shader capture.
                // First upload just X, then complete the split packet.
                write_packet({{0x1ea4,58},{0xb80,std::bit_cast<uint32_t>(.25f)}});
                bridge.SyncFixedDiffuseShader(device,true);
                auto split=bridge.Snapshot();
                if(split.vsc[58][0]!=.25f||split.vsc[58][1]!=-32.f)
                    throw std::runtime_error("Partial reserved constant upload lost");
                write_packet({{0xb84,std::bit_cast<uint32_t>(.5f)},
                    {0xb88,0},{0xb8c,std::bit_cast<uint32_t>(1.f)}});
                write_packet({{0x1e9c,0},
                    {0xb00,0},{0xb04,(1u<<21)|0x1b},{0xb08,2u<<26},{0xb0c,0xf800},
                    {0xb10,0},{0xb14,(1u<<21)|(58u<<13)|0x1b},{0xb18,3u<<26},{0xb1c,0xf819}});
                bridge_mem.Write32(device+0x1a04,surface);
                bridge_mem.Write32(device+0x1a08,depth_surface);
                bridge.SyncVulkanTargetMirrors(device);
                bridge.SyncFixedDiffuseShader(device,true);
                if(bridge.Snapshot().vsc[58]!=std::array<float,4>{.25f,.5f,0,1})
                    throw std::runtime_error("Captured viewport constant overwritten");
                bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true);
                Expect("captured reserved constant shader",backend.ReadPixel(32,32),{64,128,0,255});
                write_packet({{0x1ea4,58},{0xb80,0}});
                bridge.SyncVulkanTargetMirrors(device);
                bridge.SyncFixedDiffuseShader(device,true);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true);
                Expect("explicit zero reserved constant",backend.ReadPixel(32,32),{0,128,0,255});
                // A stale D3DRS_LIGHTING must not affect a vertex program draw
                // (no normal, material or light is needed or consulted).
                auto lit=bridge.Snapshot();lit.rs[kRsLighting]=1;
                bridge.AdoptLiveSetters(lit);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true);
                Expect("vertex program ignores fixed lighting enable",backend.ReadPixel(32,32),{0,128,0,255});
                lit.rs[kRsLighting]=0;
                // The fixed stages feed a program draw without a pixel shader:
                // SELECTARG1(DIFFUSE) is valid, an unsupported op is rejected.
                lit.tss[0][kTssColorOp]=lit.tss[0][kTssAlphaOp]=2;
                lit.tss[0][kTssColorArg1]=lit.tss[0][kTssAlphaArg1]=0;lit.tss[0][kTssResultArg]=1;
                bridge.AdoptLiveSetters(lit);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true);
                Expect("vertex program with fixed stage 0",backend.ReadPixel(32,32),{0,128,0,255});
                // A stage that reads a texture it lacks passes the current
                // colour, as the XDK's combiner builder does (shared
                // MakePixelKey rule; RP6 2cdfbb6 stage=1 op=3 arg=2 stopped
                // the game). SELECTARG2(TEXTURE) on an unbound stage 1.
                if(lit.textures[1])throw std::runtime_error("Test expects stage 1 unbound");
                lit.tss[1][kTssColorOp]=lit.tss[1][kTssAlphaOp]=3;
                lit.tss[1][kTssColorArg2]=lit.tss[1][kTssAlphaArg2]=2;lit.tss[1][kTssResultArg]=1;
                bridge.AdoptLiveSetters(lit);
                bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true);
                Expect("unbound stage texture passes current",backend.ReadPixel(32,32),{0,128,0,255});
                lit.tss[1][kTssColorOp]=lit.tss[1][kTssAlphaOp]=1;lit.tss[1][kTssColorArg2]=lit.tss[1][kTssAlphaArg2]=0;
                lit.tss[0][kTssColorOp]=17;bridge.AdoptLiveSetters(lit);
                bool program_stage_rejected=false;
                try{bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true);}
                catch(const std::logic_error& e){program_stage_rejected=std::string(e.what())=="Unsupported fixed texture operation";}
                if(!program_stage_rejected)throw std::runtime_error("Unsupported fixed stage accepted on a program draw");
                for(auto& stage:lit.tss){stage.fill(0);stage[kTssColorOp]=stage[kTssAlphaOp]=1;}
                bridge.AdoptLiveSetters(lit);
                // Two-sided lighting on vertex programs: a program without
                // oB0/oB1 keeps its front colour on both windings; one that
                // writes oB0 shows it on the back face only.
                auto both_faces=[&](const char* what){
                    std::array<std::array<uint8_t,4>,2> seen{};
                    const uint32_t faces[2]={0x900,0x901};
                    for(unsigned i=0;i<2;++i){
                        lit.rs[kRsTwoSidedLighting]=1;lit.rs[kRsFrontFace]=faces[i];
                        bridge.AdoptLiveSetters(lit);
                        call("D3DDevice_Clear",{0,0,0xf0,0xff000000,std::bit_cast<uint32_t>(1.f),0});
                        bridge.ReplayCapturedShaderDiagnostic(5,0,3,0,true);
                        seen[i]=backend.ReadPixel(32,32);
                    }
                    std::fprintf(stderr,"%s: %d,%d,%d / %d,%d,%d\n",what,seen[0][0],seen[0][1],seen[0][2],seen[1][0],seen[1][1],seen[1][2]);
                    return seen;
                };
                const std::array<uint8_t,4> front_green{0,128,0,255},back_red{255,0,0,255};
                auto no_back=both_faces("two-sided program without oB0");
                if(no_back[0]!=front_green||no_back[1]!=front_green)
                    throw std::runtime_error("Program without back colour changed with facing");
                write_packet({{0x1ea4,57},{0xb80,std::bit_cast<uint32_t>(1.f)},{0xb84,0},{0xb88,0},
                    {0xb8c,std::bit_cast<uint32_t>(1.f)}});
                bridge_mem.Write32(decl+8,3);bridge_mem.Write32(decl+12,3);
                write_packet({{0x1e9c,0},
                    {0xb00,0},{0xb04,(1u<<21)|0x1b},{0xb08,2u<<26},{0xb0c,0xf800},
                    {0xb10,0},{0xb14,(1u<<21)|(58u<<13)|0x1b},{0xb18,3u<<26},{0xb1c,0xf818},
                    {0xb20,0},{0xb24,(1u<<21)|(57u<<13)|0x1b},{0xb28,3u<<26},{0xb2c,0xf839}});
                bridge.SyncVulkanTargetMirrors(device);
                bridge.SyncFixedDiffuseShader(device,true);
                auto with_back=both_faces("two-sided program writing oB0");
                if(!((with_back[0]==front_green&&with_back[1]==back_red)||(with_back[0]==back_red&&with_back[1]==front_green)))
                    throw std::runtime_error("Program oB0 not used on the back face");
                lit.rs[kRsTwoSidedLighting]=0;lit.rs[kRsFrontFace]=0;bridge.AdoptLiveSetters(lit);
            }
            std::puts("PASS D3D8 bridge Clear/Draw/Present -> Vulkan -> Xbox memory and rotation");
        }
        std::puts("PASS Vulkan draws, Xbox depth/stencil, checked guest vertex/index assembly, BGRA and DXT1 staging, guest surface readback");
    }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
