#pragma once
#include "xbox_guest_address_space.h"
#include "gpu/state.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <bitset>
#include <vector>
#include <stdexcept>
#include <cstdio>
#include <string>
namespace hulkpocket {
struct Nv2aMethod {uint32_t method,value;};
// Decode the XDK scratch buffer method packets, as in upstream Walk.
// Reject control-flow packets, nonzero subchannels and truncated input.
// The parser itself does not execute GPU commands.
inline std::vector<Nv2aMethod> DecodeNv2aMethods(XboxGuestAddressSpace& mem,uint32_t begin,uint32_t end){
    if(begin%4||end%4||end<begin||end-begin>0x100000||!mem.IsCommitted(begin,end-begin))
        throw std::invalid_argument("Invalid NV2A scratch buffer bounds");
    std::vector<Nv2aMethod> result;
    for(uint64_t p=begin;p<end;){
        uint32_t head=mem.Read32(uint32_t(p));p+=4;
        auto method=head&0x1ffcu,n=(head>>18)&0x7ffu;
        bool repeated=(head&0x40000000u)!=0;
        if((head&0xa003e003u)||uint64_t(n)*4>end-p||
            (!repeated&&n&&method+4*(n-1)>0x1ffc))
            throw std::invalid_argument("Unsupported or malformed NV2A packet");
        for(uint32_t i=0;i<n;++i,p+=4)
            result.push_back({method+(repeated?0:4*i),mem.Read32(uint32_t(p))});
    }
    return result;
}

// NV097_SET_TEXGEN_{S,T,R,Q}: stage stride 0x10; zero disables
// automatic coordinates. NV097_SET_TEXTURE_CONTROL0: stage stride
// 0x40; zero disables the hardware sampler and its auxiliary modes.
// Source: XboxDev/nxdk lib/pbkit/nv_regs.h. Nonzero raw values are
// not yet translated into sampler/coordinate-generation semantics.
inline bool IsDisabledTextureMethod(uint32_t m){
    return (m>=0x03c0&&m<=0x03fc&&m%4==0)||
           m==0x1b0c||m==0x1b4c||m==0x1b8c||m==0x1bcc;
}
// NV097 state registers verified against nxdk nv_regs.h. These are
// configuration writes, not draw/clear/transfer commands. Preserve the
// hardware words, including zero clip values, without claiming a GLES
// translation. The bridge must stop before drawing until they are translated.
inline bool IsPendingRawConfiguration(uint32_t m){
    if(m>=0x1b28&&m<=0x1bfc&&m%4==0&&(m&0x3f)>=0x28)return true;
    switch(m){
        case 0x0200:case 0x0204: // surface clip
        case 0x02b4:case 0x02c0:case 0x02e0: // window clip type and first rectangle
        case 0x0394:case 0x0398: // depth clip min/max
        case 0x0a20:case 0x0a24:case 0x0a28:case 0x0a2c: // viewport offset
        // NV097_SET_VIEWPORT_SCALE (nxdk nv_regs.h). The XDK derives it from the
        // D3D viewport (RP6 4e01e8d: 0x0AF0=320.0 for a 640-wide viewport), the
        // same guest mirror the live path translates; retained like the offset.
        case 0x0af0:case 0x0af4:case 0x0af8:case 0x0afc:
        // Packed current vertex attributes (NV097_SET_VERTEX_DATA4UB).
        // Retain values; their use by missing shader inputs is not translated.
        case 0x194c:case 0x1950:case 0x195c:case 0x1960:
        case 0x1e78: // shader other-stage input
            return true;
        default:return false;
    }
}
struct Nv2aConstantCursor {
    uint32_t reg=0,component=0;
    bool loaded=false,pending_raw_configuration=false;
    // Track which reserved viewport components actually came from NV2A.
    // A zero upload is still authoritative; incomplete packets can span drains.
    std::array<uint8_t,2> viewport_constant_seen{};
    // Offset and format may arrive in separate packets. Retain per-stage
    // presence independently of their values (physical offset zero is legal).
    std::array<uint8_t,4> texture_words{}, texture_dirty{};
    std::array<bool,4> texture_control{};
    std::bitset<0x800> combiner_seen{};
    std::array<uint8_t,4> bump_seen{};
    std::bitset<4> palette_seen{};
    // Keep raw texgen and v11 current attribute across setter snapshots.
    std::array<std::array<uint32_t,4>,4> texgen{};
    bool shadow_compare_seen=false;
    uint32_t shadow_compare=0;
    bool current_v11_seen=false;
    uint32_t current_v11=0;
    uint16_t current_4ub_seen=0; // NV097_SET_VERTEX_DATA4UB slots written

    // Surface state writes may be split between scratch drains. Validate
    // at the next actual target-use boundary, after guest mirrors update.
    uint8_t surface_pending=0;
    std::array<uint32_t,136*4> program{};
    std::bitset<136*4> program_seen{};
    uint32_t program_word=0,program_start=0,execution_mode=0;
    bool program_load_seen=false,program_start_seen=false,execution_mode_seen=false,context_write=false;
    bool execution_range_priv=false;
    // NV097_SET_EYE_VECTOR, retained for the fixed specular check.
    bool eye_vector_seen=false;
    std::array<float,3> eye_vector{};
    bool TextureReady(unsigned stage)const{
        return texture_words.at(stage)==3&&texture_dirty.at(stage)&&
            (texture_dirty.at(stage)==3||texture_control.at(stage));
    }
    void TextureInspected(unsigned stage){
        texture_dirty.at(stage)=0;texture_control.at(stage)=false;
    }
};
// NV097 combiner registers, matching XDK D3DPIXELSHADERDEF and nxdk nv_regs.h.
// Stage-program is 0x1e70. Do not confuse it with transform microcode.
inline bool IsCombinerMethod(uint32_t m){
    using namespace gpu;
    auto range=[&](uint32_t b){return m>=b&&m<b+32&&m%4==0;};
    return range(kMPsAlphaInputs)||range(kMPsConstant0)||range(kMPsConstant1)||
           range(kMPsAlphaOutputs)||range(kMPsRgbInputs)||range(kMPsRgbOutputs)||
           m==kMPsFinalAbcd||m==kMPsFinalEfgh||m==kMPsCompareMode||
           m==kMPsFinalConstant0||m==kMPsFinalConstant1||m==kMPsCombinerCount||
           m==0x1e70||m==kMPsDotMapping||m==kMPsInputTexture;
}
// The combiner methods in ascending order (computed once). Replays copy
// these registers per draw; scanning all 2048 method slots through
// IsCombinerMethod cost ~30k comparisons per draw (RP6 daf653d: the bridge
// spent ~16 ms per frame in heavy scenes).
inline const std::vector<uint32_t>& CombinerMethods(){
    static const std::vector<uint32_t> list=[]{
        std::vector<uint32_t> v;
        for(uint32_t m=0;m<0x2000;m+=4)if(IsCombinerMethod(m))v.push_back(m);
        return v;
    }();
    return list;
}
// D3DPIXELSHADERDEF index of an NV097 combiner register (XDK layout,
// Cxbx-Reloaded X_D3DPIXELSHADERDEF): 0-7 alpha inputs, 8/9 final, 10-17 and
// 18-25 stage constants, 26-33 alpha outputs, 34-41 rgb inputs, 42 compare,
// 43/44 final constants, 45-52 rgb outputs, 53 count, 54 texture modes,
// 55 dot mapping, 56 input texture.
inline unsigned CombinerDefIndex(uint32_t m){
    using namespace gpu;
    auto in=[&](uint32_t b,unsigned base)->int{return m>=b&&m<b+32&&m%4==0?int(base+(m-b)/4):-1;};
    for(auto [b,base]:{std::pair<uint32_t,unsigned>{kMPsAlphaInputs,0},{kMPsConstant0,10},{kMPsConstant1,18},
                       {kMPsAlphaOutputs,26},{kMPsRgbInputs,34},{kMPsRgbOutputs,45}})
        if(int i=in(b,base);i>=0)return unsigned(i);
    switch(m){
        case kMPsFinalAbcd:return 8;case kMPsFinalEfgh:return 9;case kMPsCompareMode:return 42;
        case kMPsFinalConstant0:return 43;case kMPsFinalConstant1:return 44;case kMPsCombinerCount:return 53;
        case 0x1e70:return 54;case kMPsDotMapping:return 55;case kMPsInputTexture:return 56;
        default:throw std::logic_error("Not an NV2A combiner register");
    }
}
// Rebuild the active pixel shader from the combiner registers the XDK pushed.
// guest_def is the title's own X_D3DPIXELSHADERDEF (60 dwords) for this
// handle, when readable. The XDK pushes most of it in SetPixelShader but
// writes some registers (the final combiner, texture modes) from its draw
// path, which the live draw hooks replace (RP6 89aa057). A register never
// pushed is taken from guest_def; a pushed program register must equal it.
// Constants keep the pushed value (SetPixelShaderConstant). from_def lists
// the registers taken from guest_def.
inline std::shared_ptr<gpu::PixelShader> CaptureNv2aCombiner(const gpu::State& s,const Nv2aConstantCursor& cursor,uint32_t handle,
    const uint32_t* guest_def=nullptr,std::vector<uint32_t>* from_def=nullptr){
    using namespace gpu;
    if(!handle)throw std::invalid_argument("No active guest pixel shader");
    auto get=[&](uint32_t m){
        const unsigned i=CombinerDefIndex(m);
        const bool constant=(i>=10&&i<26)||i==43||i==44;
        char detail[112];
        if(cursor.combiner_seen.test(m/4)){
            const auto v=s.simple[m/4];
            if(guest_def&&!constant&&v!=guest_def[i]){
                std::snprintf(detail,sizeof(detail),"Pushed NV2A combiner register %04X=%08X disagrees with pixel shader definition %08X",
                    m,v,guest_def[i]);
                throw std::logic_error(detail);
            }
            return v;
        }
        if(!guest_def){
            std::snprintf(detail,sizeof(detail),"Incomplete NV2A pixel shader state: %04X never pushed",m);
            throw std::logic_error(detail);
        }
        if(from_def&&std::find(from_def->begin(),from_def->end(),m)==from_def->end())from_def->push_back(m);
        return guest_def[i];
    };
    auto shader=std::make_shared<PixelShader>();shader->handle=handle;
    auto* d=shader->def;
    d[53]=get(kMPsCombinerCount);unsigned n=d[53]&255;
    if(n>8)throw std::invalid_argument("Invalid guest combiner count");
    d[8]=get(kMPsFinalAbcd);d[9]=get(kMPsFinalEfgh);
    d[43]=get(kMPsFinalConstant0);d[44]=get(kMPsFinalConstant1);
    d[54]=get(0x1e70);
    // Dependent AR/GB samples read an earlier stage's color. The
    // shared shader translator uses stage zero implicitly for stage one.
    for(unsigned i=0;i<4;++i){
        auto mode=(d[54]>>(5*i))&31;
        if(mode!=0&&mode!=1&&mode!=2&&mode!=3&&mode!=4&&mode!=5&&mode!=6&&mode!=7&&mode!=0xf&&mode!=0x10)
            throw std::logic_error("Unintegrated captured pixel texture mode");
        if(mode==5)d[42]=get(kMPsCompareMode);
        if(mode==6||mode==7||mode==0xf||mode==0x10){
            if(!i)throw std::logic_error("Dependent pixel stage cannot be first");
            if(i>=2)d[56]=get(kMPsInputTexture);
            unsigned source=i==1?0:(d[56]>>(i==2?16:20))&15;
            if(source>=i)throw std::logic_error("Invalid dependent pixel source stage");
            auto previous=(d[54]>>(5*source))&31;
            if(previous!=1&&previous!=2&&previous!=3&&previous!=4&&previous!=6&&previous!=7&&previous!=0xf&&previous!=0x10)
                throw std::logic_error("Dependent pixel source has no color");
        }
    }
    for(unsigned i=0;i<n;++i){
        d[i]=get(kMPsAlphaInputs+4*i);d[26+i]=get(kMPsAlphaOutputs+4*i);
        d[34+i]=get(kMPsRgbInputs+4*i);d[45+i]=get(kMPsRgbOutputs+4*i);
        d[10+i]=get(kMPsConstant0+4*i);d[18+i]=get(kMPsConstant1+4*i);
    }
    // Shared factors must come from stage zero, even when later stages use them.
    if(n){d[10]=get(kMPsConstant0);d[18]=get(kMPsConstant1);}
    // Constant mappings (D3D runtime only, not hardware) for later constant updates.
    if(guest_def){d[57]=guest_def[57];d[58]=guest_def[58];d[59]=guest_def[59];}
    return shader;
}
// NV097 transform upload/selection: slots hold four dwords, the upload
// window advances the hardware cursor across packets. Keep prior slots
// when another program is loaded; a shader can select an existing range.
inline std::vector<uint32_t> CaptureNv2aVertexProgram(const Nv2aConstantCursor& c,uint32_t instructions){
    if(!c.execution_mode_seen||c.execution_mode!=2||!c.program_start_seen||c.context_write||
       !instructions||instructions>136||c.program_start>136-instructions)
        throw std::logic_error("Unsupported or incomplete NV2A vertex selection");
    std::vector<uint32_t> result;result.reserve(instructions*4);
    for(uint32_t i=0;i<instructions*4;++i){
        auto pos=c.program_start*4+i;
        if(!c.program_seen.test(pos))throw std::logic_error("Incomplete NV2A vertex program upload");
        auto v=c.program[pos];result.push_back(v);
        if(i%4==3&&bool(v&1)!=(i+1==instructions*4))
            throw std::logic_error("NV2A vertex program termination mismatch");
    }
    return result;
}
// Length of the captured program at the selected start slot, up to its
// final-instruction flag. A pass-through vertex shader object carries no
// function data: the XDK uploads its own program, so its length comes from
// the upload itself (every word must have been written).
inline uint32_t CapturedNv2aProgramLength(const Nv2aConstantCursor& c){
    if(!c.execution_mode_seen||c.execution_mode!=2||!c.program_start_seen)
        throw std::logic_error("NV2A pass-through shader without selected program");
    for(uint32_t i=c.program_start;i<136;++i){
        if(!c.program_seen.test(i*4+3))throw std::logic_error("Incomplete NV2A pass-through program upload");
        if(c.program[i*4+3]&1u)return i-c.program_start+1;
    }
    throw std::logic_error("NV2A pass-through program has no final instruction");
}
// State-only method subset, based on XboxXBERecomp ApplyConstant/SetSimple.
// Entire batch validated before committing; do not silently drop a method.
// Immediate draws, texture commands, reports, and GPU control flow are pending.
inline void ApplyNv2aState(gpu::State& state,Nv2aConstantCursor& cursor,
    const std::vector<Nv2aMethod>& methods,bool capture_combiner=false){
    auto simple=state.simple;
    auto constants=state.vsc;
    auto next=cursor;
    for(auto [m,v]:methods){
        if(capture_combiner){
            if(m==0x1e94){
                // NV097_SET_TRANSFORM_EXECUTION_MODE (nxdk nv_regs.h): bits 0-1 MODE
                // (0 fixed, 2 program), bits 2+ RANGE_MODE (0 user, 1 priv). PRIV only
                // widens the program's constant window to all 192 registers, which the
                // translation already exposes (cbuffer c[192], captured vsc[192]); the
                // XDK selects it in 192-constant mode (RP6 b83886a stopped on it).
                if(v!=0&&v!=2&&v!=4&&v!=6){
                    char detail[80];std::snprintf(detail,sizeof(detail),"Unsupported NV2A transform execution mode %08X",v);
                    throw std::logic_error(detail);
                }
                next.execution_mode=v&3u;next.execution_range_priv=(v&4u)!=0;
                next.execution_mode_seen=true;simple[m/4]=v;continue;
            }
            if(m==0x1e98){
                if(v)throw std::logic_error("NV2A vertex context writes not integrated");
                next.context_write=false;simple[m/4]=v;continue;
            }
            if(m==0x1e9c||m==0x1ea0){
                if(v>=136)throw std::invalid_argument("NV2A program slot out of range");
                if(m==0x1e9c){next.program_word=v*4;next.program_load_seen=true;}
                else{next.program_start=v;next.program_start_seen=true;}
                simple[m/4]=v;continue;
            }
            if(m>=0xb00&&m<0xb80&&m%4==0){
                if(!next.program_load_seen||next.program_word>=next.program.size())
                    throw std::invalid_argument("NV2A program data without valid load cursor");
                next.program[next.program_word]=v;next.program_seen.set(next.program_word++);
                continue;
            }
        }
        if(m==0x1ea4){
            if(v>=constants.size())throw std::invalid_argument("NV2A constant index out of range");
            next.reg=v;next.component=0;next.loaded=true;continue;
        }
        if(m>=0xb80&&m<0xc00){
            if(!next.loaded||next.reg>=constants.size()||next.component>=4)
                throw std::invalid_argument("NV2A constant data without valid register");
            if(capture_combiner&&(next.reg==58||next.reg==59))
                next.viewport_constant_seen[next.reg-58]|=uint8_t(1u<<next.component);
            constants[next.reg][next.component++]=std::bit_cast<float>(v);
            if(next.component==4){next.component=0;++next.reg;}
            continue;
        }
        // NV097_BREAK_VERTEX_BUFFER_CACHE. The synchronous host assembler
        // rereads guest vertex memory for each draw and has no vertex cache.
        if(m==0x1710){
            if(v)throw std::logic_error("Unsupported vertex cache break argument");
            continue;
        }
        // Surface reprogramming packet of the XDK SetRenderTarget (RP6 f22580f:
        // the 320x240 bloom target after the effects CopyRects). Register facts
        // from nxdk lib/pbkit/nv_regs.h (fafbe41b) and, for 0x1D7C, xemu
        // hw/xbox/nv2a/nv2a_regs.h (bac5e7d0).
        if(capture_combiner){
            // NV097_NO_OPERATION / NV097_WAIT_FOR_IDLE bracket the surface
            // writes. Methods are applied in order and the host backend is
            // synchronous, so both only order work. A nonzero NO_OPERATION
            // argument requests a software notify, which is not integrated.
            // NV097_FLIP_STALL (0x0130, nxdk nv_regs.h) waits for a pending flip
            // before rendering continues; the census places it in two
            // SetRenderTarget paths (RP6 6c37438). Presentation here is
            // synchronous on the host, so it also only orders work.
            if(m==0x0100||m==0x0110||m==0x0130){
                if(v){
                    char detail[80];std::snprintf(detail,sizeof(detail),"NV2A %s with argument %08X not integrated",
                        m==0x0100?"NO_OPERATION":m==0x0110?"WAIT_FOR_IDLE":"FLIP_STALL",v);
                    throw std::logic_error(detail);
                }
                continue;
            }
            // NV097_SET_CONTROL0: STENCIL_WRITE_ENABLE (bit 0) and
            // TEXTURE_PERSPECTIVE_ENABLE (bit 20) only. Float Z (bit 12),
            // Z_PERSPECTIVE (bit 16, W buffer) and colour-space conversion
            // (bits 28-31) change depth or colour results and stay rejected.
            if(m==0x0290){
                if(v&~0x00100001u){
                    char detail[80];std::snprintf(detail,sizeof(detail),"Unsupported NV2A CONTROL0 %08X",v);
                    throw std::logic_error(detail);
                }
                simple[m/4]=v;next.pending_raw_configuration=true;continue;
            }
            // NV097_SET_DEPTH_TEST_ENABLE / SET_STENCIL_TEST_ENABLE. The XDK
            // writes 0 when the new target has no depth surface (zeta offset
            // 0, validated by the bridge). The draw path keeps using the D3D
            // render states; a bound depth surface is required for them.
            if(m==0x030c||m==0x032c){
                if(v>1)throw std::logic_error("Invalid NV2A depth/stencil test enable");
                simple[m/4]=v;next.pending_raw_configuration=true;continue;
            }
            // NV097_SET_EYE_VECTOR (nxdk nv_regs.h, three floats): the eye
            // direction of the fixed-function specular term without a local
            // viewer. Vertex programs ignore it (RP6 2e807f2 wrote it before an
            // effect-pass DrawVerticesUP drawn with a vertex program). Retained;
            // the bridge rejects fixed specular draws without a local viewer
            // once it is set, as the shared FixedVertexHlsl assumes (0,0,1).
            if(m>=0x181c&&m<=0x1824){
                const float f=std::bit_cast<float>(v);
                if(!std::isfinite(f)){
                    char detail[80];std::snprintf(detail,sizeof(detail),"Nonfinite NV2A eye vector %04X=%08X",m,v);
                    throw std::invalid_argument(detail);
                }
                next.eye_vector[(m-0x181c)/4]=f;next.eye_vector_seen=true;
                simple[m/4]=v;continue;
            }
            // NV097_SET_LINE_WIDTH (6.3 fixed, max 63 << 3): lines only.
            if(m==0x0380){
                if(v>(63u<<3))throw std::logic_error("Invalid NV2A line width");
                simple[m/4]=v;next.pending_raw_configuration=true;continue;
            }
            // NV097_SET_ANTI_ALIASING_CONTROL: bit 0 enable, sample mask in
            // bits 16-31. Only disabled multisampling matches the targets.
            if(m==0x1d7c){
                if(v&0xffffu){
                    char detail[80];std::snprintf(detail,sizeof(detail),"Unsupported NV2A anti-aliasing control %08X",v);
                    throw std::logic_error(detail);
                }
                simple[m/4]=v;next.pending_raw_configuration=true;continue;
            }
        }
        if(capture_combiner&&m==gpu::kMCountEnable){
            if(v>1)throw std::logic_error("Invalid NV2A visibility count enable");
            simple[m/4]=v;continue;
        }
        if(capture_combiner&&m==0x1e6c){
            if(v>7)throw std::logic_error("Invalid NV2A shadow compare");
            next.shadow_compare_seen=true;next.shadow_compare=v;simple[m/4]=v;continue;
        }
        if(capture_combiner&&(m==gpu::kMBlendColor||m==gpu::kMStencilWriteMask||m==gpu::kMStencilFunc||m==gpu::kMStencilRef||
           m==gpu::kMStencilMask||m==gpu::kMStencilZFail||m==gpu::kMStencilPass||
           m==gpu::kMSolidOffsetEnable||m==gpu::kMSlopeScale||m==gpu::kMDepthOffset)){
            simple[m/4]=v;continue;
        }
        // NV097_SET_SURFACE_{FORMAT,PITCH,COLOR_OFFSET,ZETA_OFFSET}.
        // Retain only the supported single-sample pitched color profile.
        // The bridge checks exact guest resource layout before use.
        if(capture_combiner&&m>=0x0208&&m<=0x0214&&m%4==0){
            if(m==0x0208&&((v&0xf)!=8||((v>>8)&0xff)!=1||
               (((v>>4)&15)!=0&&((v>>4)&15)!=2)))
                throw std::logic_error("Unsupported NV2A surface format");
            if((m==0x0210||m==0x0214)&&(v>=0x04000000u||v%4))
                throw std::logic_error("Invalid NV2A surface offset");
            simple[m/4]=v;next.surface_pending|=uint8_t(1u<<((m-0x0208)/4));
            next.pending_raw_configuration=true;continue;
        }
        if(capture_combiner&&IsCombinerMethod(m)){
            simple[m/4]=v;next.combiner_seen.set(m/4);next.pending_raw_configuration=true;continue;
        }
        // NV097 per-stage matrix register order is 00,01,11,10;
        // scale and offset follow. Stage zero is not a bump destination.
        if(capture_combiner&&m>=0x1b68&&m<=0x1bfc&&(m&0x3f)>=0x28&&m%4==0){
            unsigned stage=(m-0x1b00)/0x40,field=((m&0x3f)-0x28)/4;
            simple[m/4]=v;next.bump_seen[stage]|=uint8_t(1u<<field);
            next.pending_raw_configuration=true;continue;
        }
        // NV097_SET_VERTEX_DATA4UB + 11*4: current v11, not a draw.
        // Missing programmable inputs that consume it are guarded at replay.
        if(capture_combiner&&m==0x196c){
            next.current_v11_seen=true;next.current_v11=v;next.current_4ub_seen|=1u<<11;
            simple[m/4]=v;next.pending_raw_configuration=true;continue;
        }
        // NV097_SET_VERTEX_DATA4UB for the other attributes: the current value
        // used when no stream supplies that input. RP6 0445ffc: v10 =
        // FF000000 (0,0,0,1) before a draw whose stage 1 coordinates come
        // from reflection texgen. Retained; a vertex program that reads such
        // an input without a stream is rejected at replay (only v11 is
        // translated), and fixed draws already require a declared UV set.
        if(capture_combiner&&m>=0x1940&&m<0x1980&&m%4==0){
            next.current_4ub_seen|=uint16_t(1u<<((m-0x1940)/4));
            simple[m/4]=v;next.pending_raw_configuration=true;continue;
        }
        // NV097_SET_TEXGEN_S/T/R/Q. Admit the observed reflection-map
        // state and disables, not unimplemented linear/sphere modes.
        if(capture_combiner&&m>=0x03c0&&m<=0x03fc&&m%4==0){
            if(v!=0&&v!=0x8512)throw std::logic_error("Unsupported raw NV2A texgen mode");
            auto stage=(m-0x03c0)/16,coord=((m-0x03c0)%16)/4;
            next.texgen[stage][coord]=v;simple[m/4]=v;
            if(v)next.pending_raw_configuration=true;
            continue;
        }
        if(IsPendingRawConfiguration(m)){
            simple[m>>2]=v;next.pending_raw_configuration=true;continue;
        }
        // NV097 texture registers, four units at stride 0x40. Keep
        // actual words and presence; resource decoding happens in the bridge.
        // These are state writes, not proof of a translated sampler.
        if(m>=0x1b00&&m<0x1c00){
            auto stage=(m-0x1b00)/0x40,off=m&0x3f;
            if(off==0||off==4){
                const uint8_t bit=off==0?1u:2u;
                next.texture_words[stage]|=bit;
                next.texture_dirty[stage]|=bit;
                simple[m>>2]=v;next.pending_raw_configuration=true;continue;
            }
            if(off==0x20&&capture_combiner)next.palette_seen.set(stage);
            if(off==8||off==0x10||off==0x14||off==0x1c||off==0x20||off==0x24){
                simple[m>>2]=v;next.pending_raw_configuration=true;continue;
            }
            if(off==0xc){
                if(v&&next.texture_words[stage]!=3)
                    throw std::logic_error("Enabled raw texture without offset and format");
                if(next.texture_words[stage]==3&&next.texture_dirty[stage])
                    next.texture_control[stage]=true;
                if(v)next.pending_raw_configuration=true;
                simple[m>>2]=v;continue;
            }
        }
        if(IsDisabledTextureMethod(m)){
            if(v)throw std::logic_error("Enabled raw NV2A texture control/texgen not integrated");
            simple[m>>2]=v;continue;
        }
        switch(m){
            case gpu::kMBlendEnable:case gpu::kMSrcBlend:case gpu::kMDestBlend:
            case gpu::kMBlendOp:case gpu::kMZFunc:case gpu::kMColorWriteEnable:
            case gpu::kMAlphaTestEnable:case gpu::kMAlphaFunc:case gpu::kMAlphaRef:
            case gpu::kMZWriteEnable:
                simple[m>>2]=v;break;
            default:{
                char detail[96];
                std::snprintf(detail,sizeof(detail),"NV2A method not integrated: %04X=%08X",m,v);
                throw std::logic_error(detail);
            }
        }
    }
    state.simple=simple;state.vsc=constants;cursor=next;
}
}
