#include "hulk_lua_protect.h"
#include <cassert>
#include <cstdio>
#include <vector>
using namespace hulkpocket;
// Host checks of the Lua protected-call replacement with a fake guest image.
int main(){
    std::vector<uint8_t> image(0x100000);
    uint8_t* base=image.data();
    constexpr uint32_t L=0x1000,kStack=0x80000,kSeh=0x2000,kFs=0x3000;
    auto rd=[&](uint32_t a){return LuaRead32(base,a);};
    auto wr=[&](uint32_t a,uint32_t v){LuaWrite32(base,a,v);};
    X86Context ctx{};ctx.fs_base=kFs;wr(kFs,kSeh);
    // Caller frame: return address, L, f, ud (cdecl).
    auto enter=[&](uint32_t esp,uint32_t f,uint32_t ud){
        ctx.esp=esp;wr(esp,0xdead0001u);wr(esp+4,L);wr(esp+8,f);wr(esp+12,ud);
    };
    // A guest "throw": luaD_throw(L, code) from inside the protected function.
    auto guest_throw=[&](uint32_t code){
        ctx.esp-=12;wr(ctx.esp,0xdead0002u);wr(ctx.esp+4,L);wr(ctx.esp+8,code);
        const bool thrown=!LuaThrowProtected(ctx,base);
        assert(!thrown); // LuaThrowProtected throws when protected
    };
    // 1. Normal return: status 0, previous errorJmp restored, ESP popped.
    wr(L+kLuaErrorJmp,0x777);
    ctx.ebx=1;ctx.esi=2;ctx.edi=3;ctx.ebp=4;
    enter(kStack,0x500,0x600);
    LuaRawRunProtected(ctx,base,[&](X86Context& c,uint8_t*,uint32_t f){
        assert(f==0x500&&rd(c.esp+4)==L&&rd(c.esp+8)==0x600);
        const uint32_t lj=rd(L+kLuaErrorJmp);
        assert(lj==kStack-4-kLuaJmpFrame&&rd(lj)==0x777&&rd(lj+kLuaJmpStatus)==0&&c.ebp==kStack-4);
        c.esp+=4; // ret
    });
    assert(ctx.eax==0&&rd(L+kLuaErrorJmp)==0x777&&ctx.esp==kStack+4);
    assert(ctx.ebx==1&&ctx.esi==2&&ctx.edi==3&&ctx.ebp==4);
    // 2. Error inside: caught here, status returned, registers, SEH head
    // and ESP restored as a longjmp would.
    enter(kStack,0x500,0);
    LuaRawRunProtected(ctx,base,[&](X86Context& c,uint8_t*,uint32_t){
        c.ebx=0xbad;c.esi=0xbad;c.edi=0xbad;c.ebp=0xbad;wr(kFs,0x9999);
        guest_throw(2);
    });
    assert(ctx.eax==2&&rd(L+kLuaErrorJmp)==0x777&&ctx.esp==kStack+4);
    assert(ctx.ebx==1&&ctx.esi==2&&ctx.edi==3&&ctx.ebp==4&&rd(kFs)==kSeh);
    // 3. Nested protected calls: the inner error is caught by the inner
    // call only; the outer one then returns normally.
    enter(kStack,0x500,0);
    LuaRawRunProtected(ctx,base,[&](X86Context& c,uint8_t* b,uint32_t){
        const uint32_t outer=rd(L+kLuaErrorJmp);
        const uint32_t esp=c.esp-16;
        c.esp=esp;wr(esp,0xdead0003u);wr(esp+4,L);wr(esp+8,0x700);wr(esp+12,0);
        LuaRawRunProtected(c,b,[&](X86Context&,uint8_t*,uint32_t){guest_throw(3);});
        assert(c.eax==3&&rd(L+kLuaErrorJmp)==outer&&c.esp==esp+4);
        c.esp=esp+16+4; // back to the outer function's frame, then ret
    });
    assert(ctx.eax==0&&rd(L+kLuaErrorJmp)==0x777&&ctx.esp==kStack+4);
    // 4. No protected call: the throw reports false (original panic path).
    wr(L+kLuaErrorJmp,0);
    ctx.esp=kStack;wr(kStack+4,L);wr(kStack+8,1);
    assert(!LuaThrowProtected(ctx,base));
    std::puts("Lua protected-call replacement (normal, error, nested, unprotected) passed");
}
