#pragma once
#include "cpu/x86_context.h"
#include <cstdint>
#include <cstring>
namespace hulkpocket {
// Lua 5.0 protected calls in the title, host side. The title's Lua runs
// pcall-protected code through luaD_rawrunprotected (0x002152F0), which
// links a lua_longjmp record into L->errorJmp and calls _setjmp3; a script
// error reaches luaD_throw (0x002152B0), which stores the status and calls
// longjmp (0x003471D4). A static recompilation cannot jump back into the
// middle of a recompiled function, so that longjmp returned and the title
// read [1+0x10]: RP6 4ecdcf0 (and 15:05 the same day) faulted at guest
// address 0x11 under the fight action runner (0x00231F20), in a Lua table
// write (luaV_settable 0x00217980, luaH_set 0x00219EF0; names from
// Thunderclap's notes, facts only). On the console the error is caught and
// the script carries on.
//
// Here the protected call catches a C++ exception that the throw raises.
// The guest record keeps the original layout and stack position (frame
// 0x48 below the saved EBP: previous at +0, jmp_buf at +4, status at +0x44),
// so guest code that reads L->errorJmp sees what it always saw. As a real
// longjmp does, the catch restores ESP, EBP, EBX, ESI, EDI and the SEH head
// (fs:[0]) to their values at the protected call.
struct GuestLuaThrow {uint32_t jmp;};
inline constexpr uint32_t kLuaErrorJmp=0x50,kLuaJmpStatus=0x44,kLuaJmpFrame=0x48;
inline constexpr uint32_t kLuaProtectContinuation=0x00215318u; // original return point after the call
inline uint32_t LuaRead32(uint8_t* base,uint32_t a){uint32_t v;std::memcpy(&v,base+a,4);return v;}
inline void LuaWrite32(uint8_t* base,uint32_t a,uint32_t v){std::memcpy(base+a,&v,4);}
// cdecl int luaD_rawrunprotected(lua_State* L, Pfunc f, void* ud).
// `call(ctx, base, f)` runs the guest function at f with the arguments and
// return address already on the guest stack.
template<class Call> void LuaRawRunProtected(X86Context& ctx,uint8_t* base,Call&& call){
    const uint32_t entry=ctx.esp;
    const uint32_t L=LuaRead32(base,entry+4),f=LuaRead32(base,entry+8),ud=LuaRead32(base,entry+12);
    const uint32_t ebx=ctx.ebx,esi=ctx.esi,edi=ctx.edi,ebp=ctx.ebp;
    const uint32_t seh=ctx.fs_base?LuaRead32(base,ctx.fs_base):0;
    // Original frame: push ebp; mov ebp,esp; sub esp,0x48; push esi.
    const uint32_t frame=entry-4,lj=frame-kLuaJmpFrame;
    LuaWrite32(base,frame,ebp);
    LuaWrite32(base,lj,LuaRead32(base,L+kLuaErrorJmp));
    LuaWrite32(base,lj+kLuaJmpStatus,0);
    LuaWrite32(base,L+kLuaErrorJmp,lj);
    LuaWrite32(base,lj-4,esi);
    // (*f)(L, ud) with the original return point on the stack.
    ctx.ebp=frame;ctx.esp=lj-4-12;
    LuaWrite32(base,ctx.esp,kLuaProtectContinuation);
    LuaWrite32(base,ctx.esp+4,L);LuaWrite32(base,ctx.esp+8,ud);
    try{call(ctx,base,f);}
    catch(const GuestLuaThrow& t){
        // An outer protected call's record: that frame catches it, as a
        // longjmp to it would skip this one.
        if(t.jmp!=lj)throw;
        if(ctx.fs_base)LuaWrite32(base,ctx.fs_base,seh);
    }
    ctx.ebx=ebx;ctx.esi=esi;ctx.edi=edi;ctx.ebp=ebp;
    LuaWrite32(base,L+kLuaErrorJmp,LuaRead32(base,lj));
    ctx.eax=LuaRead32(base,lj+kLuaJmpStatus);
    ctx.esp=entry+4; // cdecl ret
}
// cdecl void luaD_throw(lua_State* L, int errcode). Returns false when no
// protected call is active (the caller then runs the original panic/exit).
inline bool LuaThrowProtected(X86Context& ctx,uint8_t* base){
    const uint32_t L=LuaRead32(base,ctx.esp+4),code=LuaRead32(base,ctx.esp+8);
    const uint32_t jmp=LuaRead32(base,L+kLuaErrorJmp);
    if(!jmp)return false;
    LuaWrite32(base,jmp+kLuaJmpStatus,code);
    throw GuestLuaThrow{jmp};
}
}
