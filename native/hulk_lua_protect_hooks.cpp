#include "hulk_verified_lua.h"
#if HULK_VERIFIED_LUA_PROTECT
// Strong overrides of the title's luaD_rawrunprotected / luaD_throw
// (hulk_lua_protect.h). Enabled only when tools/discover_hulk_lua.py found
// the expected original instruction sequences in this recompilation.
#include "hulk_lua_protect.h"
#include "portable_xbe_cpu_services.h"
#include <atomic>
#include <cstdio>
extern "C" void __imp__sub_002152B0(X86Context&,uint8_t*);
extern "C" __attribute__((visibility("default")))
void sub_002152F0(X86Context& ctx,uint8_t* base){
    hulkpocket::LuaRawRunProtected(ctx,base,[](X86Context& c,uint8_t* b,uint32_t f){x86_icall(c,b,f);});
}
extern "C" __attribute__((visibility("default")))
void sub_002152B0(X86Context& ctx,uint8_t* base){
    static std::atomic<unsigned> caught{0};
    const uint32_t code=hulkpocket::LuaRead32(base,ctx.esp+8);
    const unsigned n=caught.fetch_add(1,std::memory_order_relaxed)+1;
    if(hulkpocket::LuaRead32(base,hulkpocket::LuaRead32(base,ctx.esp+4)+hulkpocket::kLuaErrorJmp)){
        if(n<=16||n%1024==0)
            std::fprintf(stderr,"HULK LUA ERROR caught by protected call status=%u count=%u\n",code,n);
        hulkpocket::LuaThrowProtected(ctx,base); // throws
    }
    std::fprintf(stderr,"HULK LUA ERROR without protected call status=%u: original panic path\n",code);
    __imp__sub_002152B0(ctx,base);
}
#endif
