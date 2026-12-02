#pragma once
#include "xbox_guest_address_space.h"
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
namespace hulkpocket {
// User display options for the title (launcher checkboxes). Facts from
// Thunderclap's notes (docs/subsystems.md, docs/wine-widescreen-60fps.md),
// used as facts only and checked against this XBE's recompiled code.
inline bool DisplayOptionOn(const char* key){
    const char* p=std::getenv(key);return p&&std::strcmp(p,"1")==0;
}
// XC_VIDEO_FLAGS, non-volatile setting 8. The title's XGetVideoFlags
// (0x00356667) returns (value >> 16) & 0x5F and clears the HD bits unless
// the AV pack is HDTV. 0x8 is HDTV_480p (the existing answer), 0x1 is
// WIDESCREEN: d3dDisplay::IsModeAllowed (0x0031ADF0) then accepts the 16:9
// 640x480 modes, GetAspectRatio returns 16/9 and the cameras widen
// horizontally (Hor+). The back buffer stays 640x480 (anamorphic).
inline constexpr uint32_t kVideoFlags480p=0x00080000u,kVideoFlagWidescreen=0x00010000u;
inline uint32_t TitleVideoFlagsSetting(bool widescreen){
    return kVideoFlags480p|(widescreen?kVideoFlagWidescreen:0u);
}
// 60 fps. d3dDisplay::SwapBuffers (0x0031B190) reads the byte at 0x005554A0:
// set, it waits one vblank per frame; clear (gameplay), it waits until two
// vblanks have passed, so gameplay is paced at 30 while menus and movies
// run at 60. The step is variable (measured, clamped at 66.7 ms);
// Thunderclap's 60 fps replay matched game time within 0.2%, but a few
// gameplay actions use 1/30 constants, so this stays experimental. The byte
// is set only when the instruction that reads it is exactly
// `mov cl,[0x005554A0]` at 0x0031B198 in guest memory.
inline constexpr uint32_t kFramePaceFlag=0x005554A0u,kFramePaceRead=0x0031B198u;
inline constexpr std::array<uint8_t,6> kFramePaceReadBytes{0x8A,0x0D,0xA0,0x54,0x55,0x00};
enum class FramePaceResult {Applied,NotResident,CodeMismatch};
inline FramePaceResult ForceSixtyFps(XboxGuestAddressSpace& mem){
    if(!mem.IsCommitted(kFramePaceRead,uint32_t(kFramePaceReadBytes.size()))||!mem.IsCommitted(kFramePaceFlag,1))
        return FramePaceResult::NotResident;
    std::array<uint8_t,6> code{};mem.Read(kFramePaceRead,code.data(),code.size());
    if(code!=kFramePaceReadBytes)return FramePaceResult::CodeMismatch;
    const uint8_t one=1;mem.Write(kFramePaceFlag,&one,1);
    return FramePaceResult::Applied;
}
}
