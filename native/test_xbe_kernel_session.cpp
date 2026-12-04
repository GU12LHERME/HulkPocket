#include "xbe_kernel_session.h"
#include "hulk_kernel_objects.h"
#include "hulk_kernel_title_keys.h"
#include <cassert>
#include <atomic>
#include <cstring>
using namespace hulkpocket;
static_assert(!PreviewBudgetReached(0,0,kVulkanPreviewDrawsPerFrame));
static_assert(!PreviewBudgetReached(8191,0,kVulkanPreviewDrawsPerFrame));
static_assert(PreviewBudgetReached(8192,0,kVulkanPreviewDrawsPerFrame));
static_assert(!PreviewBudgetReached(8192,8192,kVulkanPreviewDrawsPerFrame));
static_assert(!PreviewBudgetReached(1000000,1000000,kVulkanPreviewSettersPerFrame));
static_assert(PreviewBudgetReached(1000000+65536,1000000,kVulkanPreviewSettersPerFrame));
static_assert(PreviewBudgetReached(0,1,kVulkanPreviewWaitsPerFrame));
static_assert(!PreviewBudgetReached(50000,50000,kVulkanPreviewWaitsPerFrame));
namespace {
XboxGuestAddressSpace* memory;
std::atomic<unsigned> ran{0};
void call(X86Context& c, uint8_t* base,XbeKernelSession::Callback cb,
          uint32_t ordinal,std::initializer_list<uint32_t> args) {
    const auto old=c.esp;
    c.esp-=static_cast<uint32_t>(4+4*args.size());
    memory->Write32(c.esp,0);
    unsigned i=0;
    for(auto a:args) memory->Write32(c.esp+4+4*i++,a);
    cb(c,base,ordinal);
    assert(c.esp==old);
}
int entry(X86Context* c,uint8_t* base,uint32_t addr,XbeKernelSession::Callback cb) {
    if(addr==0x13100){
        // Vertical blank callback (__cdecl, one D3DVBLANKDATA* argument).
        const auto data=memory->Read32(c->esp+4);
        assert(data&&memory->Read32(data)==memory->Read32(0x12f00)+1);
        memory->Write32(0x12f00,memory->Read32(0x12f00)+1);
        c->esp+=4;return 0;  // pop the return address only
    }
    if(addr==0x13000){
        assert(memory->Read32(c->esp+4)==0x12500);
        assert(memory->Read32(c->esp+8)==0x12345678);
        auto arg1=memory->Read32(c->esp+12),arg2=memory->Read32(c->esp+16);
        memory->Write32(0x12580,arg1);memory->Write32(0x12584,arg2);
        memory->Write32(0x12588,memory->Read32(0x12588)+1);
        call(*c,base,cb,145,{0x12540,0,0});
        c->esp+=20;return 0;
    }
    if(addr==0x2000) {
        assert(memory->Read32(c->esp+4)==0x3000);
        assert(memory->Read32(c->esp+8)==0x1234);
        const auto thread=memory->Read32(c->fs_base+0x28);
        const auto tls=memory->Read32(thread+0x28);
        assert(memory->Read32(tls)==0xdeadbeef);
        assert(memory->Read32(tls+4)==0);
        assert(memory->Read32(c->fs_base+4)-tls==24);
        assert(memory->Read32(c->fs_base+4)-memory->Read32(c->fs_base+8)>0x80000);
        call(*c,base,cb,104,{});
        assert(c->eax==thread);
        call(*c,base,cb,277,{0x10580});
        assert(memory->Read32(0x10598)==thread);
        call(*c,base,cb,294,{0x10580});
        ++ran;
        call(*c,base,cb,258,{42});
        assert(false);
    }
    // Unavailable physical Xbox device drivers return explicit failure.
    // Never invent a successful device object or leave stale output.
    memory->Write32(0x12a00,0xdeadbeef);
    call(*c,base,cb,65,{0,64,0,0x22,0,0x12a00});
    assert(c->eax==0xc0000001u&&memory->Read32(0x12a00)==0);
    call(*c,base,cb,65,{0,64,0,0x22,0,0});
    assert(c->eax==0xc000000du);
    memory->Write32(0x12a04,0xdeadbeef);
    memory->Write32(0x12a08,0xdeadbeef);
    call(*c,base,cb,84,{1,0,0,0,0x12a04,4,0x12a08,0});
    assert(c->eax==0xc0000001u&&memory->Read32(0x12a04)==0&&memory->Read32(0x12a08)==0);
    call(*c,base,cb,84,{1,0,0,0,0,4,0x12a08,0});
    assert(c->eax==0xc000000du);
    call(*c,base,cb,85,{3,0,0,0,0});assert(c->eax==0xc0000001u);
    memory->Write32(0x12a0c,0xaabbccdd);
    call(*c,base,cb,44,{5,0x12a0c});
    assert(c->eax==0x35&&memory->Read32(0x12a0c)==0xaabbcc05);
    // Real XDK records are cleared by the headless high-level input adapter.
    for(unsigned i=0;i<3;++i){
        memory->Write32(0x12b00+4*i,0xdeadbeef);
        memory->Write32(0x12b20+4*i,0xdeadbeef);
    }
    memory->Write32(0x12b0c,0x11223344);
    c->ecx=0x12b00;c->edx=0x12b20;
    call(*c,base,cb,kXapiInitDevices,{0,0});assert(c->eax==0);
    for(unsigned i=0;i<3;++i)assert(!memory->Read32(0x12b00+4*i)&&!memory->Read32(0x12b20+4*i));
    assert(memory->Read32(0x12b0c)==0x11223344);
    call(*c,base,cb,kXapiInputOpen,{0x12b20,0,0,0});assert(!c->eax);
    call(*c,base,cb,kXapiInputOpen,{0x12b00,4,0,0});assert(!c->eax);
    call(*c,base,cb,kXapiInputOpen,{0x12b00,0,0,0});auto pad_handle=c->eax;assert(pad_handle);
    memory->Write32(0x12b40,0xdeadbeef);
    call(*c,base,cb,kXapiInputGetState,{pad_handle,0x12b40});
    assert(c->eax==1167&&memory->Read32(0x12b40)==0xdeadbeef);
    call(*c,base,cb,kXapiInputGetCapabilities,{pad_handle,0x12b40});assert(c->eax==1167);
    call(*c,base,cb,kXapiInputSetState,{pad_handle,0x12b40});assert(c->eax==1167);
    call(*c,base,cb,kXapiInputClose,{pad_handle});assert(!c->eax);
    call(*c,base,cb,kXapiInputGetState,{pad_handle,0x12b40});assert(c->eax==6);
    // Explicit scripted provider: neutral/disconnected is still the default.
    assert(setenv("HULK_FRAME_LIMIT","120",1)==0);
    assert(setenv("HULK_INPUT_SCRIPT","0:START,30:A,60:LY+",1)==0);
    c->ecx=0x12b00;c->edx=0x12b20;
    call(*c,base,cb,kXapiInitDevices,{0,0});assert(c->eax==0);
    assert(memory->Read32(0x12b00)==1&&memory->Read32(0x12b04)==1);
    call(*c,base,cb,kXapiInputOpen,{0x12b00,0,0,0});pad_handle=c->eax;assert(pad_handle);
    memory->Write32(0x12b58,0xabcdef12);
    call(*c,base,cb,kXapiInputGetState,{pad_handle,0x12b40});
    assert(c->eax==0&&memory->Read32(0x12b40)==1&&memory->Read32(0x12b44)==16);
    call(*c,base,cb,kXapiInputGetState,{pad_handle,0x12b40});
    assert(c->eax==0&&memory->Read32(0x12b40)==1&&memory->Read32(0x12b58)==0xabcdef12);
    call(*c,base,cb,kXapiInputGetState,{pad_handle,0});assert(c->eax==87);
    call(*c,base,cb,kXapiInputGetCapabilities,{pad_handle,0x12b40});
    assert(c->eax==0&&(memory->Read32(0x12b40)&255)==1);
    call(*c,base,cb,kXapiInputSetState,{pad_handle,0x12b40});assert(c->eax==50);
    call(*c,base,cb,kXapiInputClose,{pad_handle});
    unsetenv("HULK_INPUT_SCRIPT");unsetenv("HULK_FRAME_LIMIT");
    c->ecx=0x12b00;c->edx=0x12b20;
    call(*c,base,cb,kXapiInitDevices,{0,0});assert(c->eax==0);
    // Physical provider hotplug must be visible even without rendering or
    // XInput polling. Ordinary kernel calls publish the XPP device record.
    preview_host.enabled.store(true);
    preview_host.Input(false,{});
    c->ecx=0x12b00;c->edx=0x12b20;
    call(*c,base,cb,kXapiInitDevices,{0,0});assert(c->eax==0);
    assert(memory->Read32(0x12b00)==0&&memory->Read32(0x12b04)==0);
    HulkPadScript::State physical_pad{};physical_pad[0]=16;physical_pad[2]=255;
    preview_host.Input(true,physical_pad);
    call(*c,base,cb,127,{});
    assert(memory->Read32(0x12b00)==1&&memory->Read32(0x12b04)==1);
    memory->Write32(0x12b04,0); // guest consumes change notification
    call(*c,base,cb,kXapiInputOpen,{0x12b00,0,0,0});pad_handle=c->eax;assert(pad_handle);
    call(*c,base,cb,kXapiInputGetState,{pad_handle,0x12b40});
    assert(c->eax==0&&memory->Read32(0x12b40)==1&&memory->Read32(0x12b44)==0x00ff0010u);
    assert(memory->Read32(0x12b04)==0);
    physical_pad[0]=0;preview_host.Input(true,physical_pad);
    call(*c,base,cb,kXapiInputGetState,{pad_handle,0x12b40});
    assert(c->eax==0&&memory->Read32(0x12b40)==2);
    preview_host.Input(false,{});
    call(*c,base,cb,127,{});
    assert(memory->Read32(0x12b00)==0&&memory->Read32(0x12b04)==1);
    call(*c,base,cb,kXapiInputGetState,{pad_handle,0x12b40});
    assert(c->eax==1167&&memory->Read32(0x12b40)==2);
    memory->Write32(0x12b04,0);
    preview_host.Input(true,{});
    call(*c,base,cb,kXapiInputGetState,{pad_handle,0x12b40});
    assert(c->eax==0&&memory->Read32(0x12b00)==1&&memory->Read32(0x12b04)==1);
    assert(memory->Read32(0x12b40)==3&&memory->Read32(0x12b44)==0);
    call(*c,base,cb,kXapiInputClose,{pad_handle});
    preview_host.Input(false,{});preview_host.enabled.store(false);
    c->ecx=0x12b00;c->edx=0x12b20;
    call(*c,base,cb,kXapiInitDevices,{0,0});assert(c->eax==0);
    HulkPadScript script;script.Configure("0:START,30:A,60:LY+",120);
    assert(script.At(0)[0]==16&&script.At(11)[0]==16&&script.At(12)[0]==0);
    assert(script.At(30)[2]==255&&script.At(42)[2]==0&&script.At(60)[12]==255&&script.At(60)[13]==127);
    bool bad_script=false;try{script.Configure("0:A,1:B",120);}catch(const std::invalid_argument&){bad_script=true;}
    assert(bad_script&&script.At(30)[2]==255);
    // Guest stack top, inaccessible guard, zeroed reuse and checked deletion.
    call(*c,base,cb,169,{0x10000,0});
    auto stack_top=c->eax;assert(stack_top&&stack_top%0x10000==0);
    assert(memory->IsCommitted(stack_top-0x10000,0x10000));
    assert(!memory->IsCommitted(stack_top-0x10001,1));
    memory->Write32(stack_top-4,0x12345678);
    call(*c,base,cb,170,{stack_top,stack_top-0x10000});
    assert(!memory->IsCommitted(stack_top-4,4));
    call(*c,base,cb,169,{0x10000,0});
    assert(c->eax==stack_top&&memory->Read32(stack_top-4)==0);
    call(*c,base,cb,170,{stack_top,stack_top-0x10000});
    call(*c,base,cb,169,{0,0});assert(!c->eax);
    // Main-thread settings and fastcall object references.
    const auto main_body=memory->Read32(c->fs_base+0x28);
    call(*c,base,cb,246,{0xfffffffeu,0,0x10f00});
    assert(c->eax==0&&memory->Read32(0x10f00)==main_body);
    call(*c,base,cb,143,{main_body,3});assert(c->eax==0);
    call(*c,base,cb,124,{main_body});assert(c->eax==3);
    call(*c,base,cb,143,{main_body,uint32_t(-2)});assert(c->eax==3);
    call(*c,base,cb,124,{main_body});assert(c->eax==uint32_t(-2));
    call(*c,base,cb,144,{main_body,1});assert(c->eax==0);
    call(*c,base,cb,144,{main_body,0});assert(c->eax==1);
    c->ecx=main_body;call(*c,base,cb,251,{});
    c->ecx=main_body;call(*c,base,cb,250,{});
    c->ecx=main_body;call(*c,base,cb,250,{});
    call(*c,base,cb,238,{});
    memory->Write32(0x10e00,0x11000);
    memory->Write32(0x10e04,1);
    call(*c,base,cb,47,{0x10e00,1});
    call(*c,base,cb,47,{0x10e00,0});
    call(*c,base,cb,35,{});assert(c->eax==16);
    call(*c,base,cb,37,{64});assert(c->eax==0);
    call(*c,base,cb,35,{});assert(c->eax==64);
    call(*c,base,cb,24,{0x104,0x10e20,0x10e24,4,0x10e28});
    assert(c->eax==0 && memory->Read32(0x10e20)==4 && memory->Read32(0x10e24)==1 && memory->Read32(0x10e28)==4);
    call(*c,base,cb,24,{7,0,0,0,0x10e28});assert(c->eax==0xc0000023u);
    // Video flags (setting 8): 480p, plus WIDESCREEN when the launcher's
    // 16:9 option is on; XGetVideoFlags reads (v >> 16) & 0x5F.
    unsetenv("HULK_WIDESCREEN");
    call(*c,base,cb,24,{8,0x10e20,0x10e24,4,0x10e28});assert(c->eax==0&&memory->Read32(0x10e24)==0x00080000u);
    setenv("HULK_WIDESCREEN","1",1);
    call(*c,base,cb,24,{8,0x10e20,0x10e24,4,0x10e28});
    assert(c->eax==0&&memory->Read32(0x10e24)==0x00090000u&&((memory->Read32(0x10e24)>>16)&0x5F)==0x9);
    unsetenv("HULK_WIDESCREEN");
    call(*c,base,cb,301,{0xc0000034u});assert(c->eax==2);
    // The file layer's statuses map to their Win32 errors; the end of a
    // directory listing must read as ERROR_NO_MORE_FILES (18) for the
    // title's save enumeration (RP6 b8a3123: it read 317).
    for(auto [status,error]:std::initializer_list<std::pair<uint32_t,uint32_t>>{
            {0x80000006u,18},{0xc000000fu,2},{0xc0000035u,183},{0xc0000101u,145},
            {0xc00000bau,5},{0xc0000103u,267},{0xc0000003u,87},{0xc000011fu,4}}){
        call(*c,base,cb,301,{status});assert(c->eax==error);
    }
    call(*c,base,cb,127,{});assert(c->eax==3375000&&c->edx==0);
    call(*c,base,cb,125,{});uint64_t before=(uint64_t(c->edx)<<32)|c->eax;
    call(*c,base,cb,151,{100});
    call(*c,base,cb,125,{});assert(((uint64_t(c->edx)<<32)|c->eax)>=before+1000);
    XboxTimeFields fields{2000,2,29,12,34,56,789,0};
    memory->Write(0x12400,&fields,sizeof(fields));
    call(*c,base,cb,304,{0x12400,0x12420});assert(c->eax==1);
    call(*c,base,cb,305,{0x12420,0x12440});
    XboxTimeFields result{};memory->Read(0x12440,&result,sizeof(result));
    assert(result.year==2000&&result.month==2&&result.day==29&&result.hour==12&&result.minute==34&&result.second==56&&result.milliseconds==789&&result.weekday==2);
    fields.year=1900;memory->Write(0x12400,&fields,sizeof(fields));
    call(*c,base,cb,304,{0x12400,0x12420});assert(c->eax==0);
    uint64_t zero=0;memory->Write(0x12420,&zero,8);
    call(*c,base,cb,305,{0x12420,0x12440});memory->Read(0x12440,&result,sizeof(result));
    assert(result.year==1601&&result.month==1&&result.day==1&&result.weekday==1);
    // Initialize a real KDPC, execute a nested guest callback, then
    // schedule a timer whose callback signals a direct event.
    call(*c,base,cb,129,{});assert(c->eax==0);
    call(*c,base,cb,103,{});assert(c->eax==2);
    c->ecx=0;call(*c,base,cb,161,{});
    call(*c,base,cb,103,{});assert(c->eax==0);
    c->ecx=3;call(*c,base,cb,160,{});assert(c->eax==0);
    c->ecx=0;call(*c,base,cb,161,{});
    call(*c,base,cb,358,{});assert(c->eax==0);
    call(*c,base,cb,107,{0x12500,0x13000,0x12345678});
    assert(memory->Read32(0x12500)==19&&memory->Read32(0x1250c)==0x13000);
    call(*c,base,cb,108,{0x12540,1,0});
    call(*c,base,cb,119,{0x12500,0x1111,0x2222});
    assert(c->eax==1&&memory->Read32(0x12580)==0x1111&&memory->Read32(0x12584)==0x2222);
    assert(memory->Read32(0x12588)==1&&memory->Read32(0x12504)==0);
    call(*c,base,cb,159,{0x12540,0,0,0,0});assert(c->eax==0&&memory->Read32(0x12544)==0);
    // Vertical blank callback: registered by observation (no stack change),
    // delivered at 60 Hz where DPCs are serviced, capped after a stall,
    // nothing delivered once unregistered.
    memory->Write32(0x12f00,0);
    // LIGHT_OBSERVER passes a copy of the guest context; arguments stay on the stack.
    auto observe=[&](uint32_t callback){
        X86Context copy=*c;copy.esp-=8;memory->Write32(copy.esp,0);memory->Write32(copy.esp+4,callback);
        cb(copy,base,kGraphicsVBlankCallbackTrace);
    };
    observe(0x13100);
    std::this_thread::sleep_for(std::chrono::milliseconds(90));
    call(*c,base,cb,103,{});
    {
        const auto delivered=memory->Read32(0x12f00);
        assert(delivered>=2&&delivered<=4);
        observe(0);
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        call(*c,base,cb,103,{});
        assert(memory->Read32(0x12f00)==delivered);
    }
    // Original XDK can inline KeInitializeEvent. Exercise an actual
    // complete header without registering it through ordinal 108.
    constexpr uint32_t inline_event=0x125c0;
    memory->Write32(inline_event,0x00040001);
    memory->Write32(inline_event+4,1);
    memory->Write32(inline_event+8,inline_event+8);
    memory->Write32(inline_event+12,inline_event+8);
    call(*c,base,cb,159,{inline_event,0,0,0,0});
    assert(c->eax==0&&memory->Read32(inline_event+4)==0);
    call(*c,base,cb,145,{inline_event,0,0});
    assert(c->eax==0&&memory->Read32(inline_event+4)==1);
    call(*c,base,cb,138,{inline_event});
    assert(c->eax==1&&memory->Read32(inline_event+4)==0);
    uint64_t poll=0;memory->Write(0x125d0,&poll,8);
    call(*c,base,cb,159,{inline_event,0,0,0,0x125d0});
    assert(c->eax==0x102&&memory->Read32(inline_event+4)==0);
    // Invalid self-list must fail without fabricating a signal.
    memory->Write32(inline_event+12,0);
    auto saved=*c;bool rejected=false;
    try{call(*c,base,cb,159,{inline_event,0,0,0,0x125d0});}
    catch(const std::runtime_error&){rejected=true;*c=saved;}
    assert(rejected&&memory->Read32(inline_event+4)==0);
    call(*c,base,cb,113,{0x12600,1});
    assert(memory->Read32(0x12600)==0x000a0009&&memory->Read32(0x12608)==0x12608);
    // Relative one-shot timer (2 ms). Pointer wait pumps the DPC.
    uint64_t due=uint64_t(int64_t(-20000));
    call(*c,base,cb,149,{0x12600,uint32_t(due),uint32_t(due>>32),0x12500});
    call(*c,base,cb,159,{0x12540,0,0,0,0});assert(c->eax==0&&memory->Read32(0x12588)==2);
    call(*c,base,cb,159,{0x12600,0,0,0,0});assert(c->eax==0&&memory->Read32(0x12604)==0);
    due=uint64_t(int64_t(-100000000));
    call(*c,base,cb,149,{0x12600,uint32_t(due),uint32_t(due>>32),0});
    call(*c,base,cb,97,{0x12600});assert(c->eax==1);
    call(*c,base,cb,97,{0x12600});assert(c->eax==0);
    // Timer handles, aliases, byte-sized previous state and wait consumption.
    call(*c,base,cb,194,{0x12800,0,1});assert(c->eax==0);
    auto timer=memory->Read32(0x12800);
    call(*c,base,cb,197,{timer,0x12804,1});assert(c->eax==0);
    timer=memory->Read32(0x12804);
    due=uint64_t(int64_t(-20000));memory->Write(0x12810,&due,8);
    memory->Write32(0x12818,0xaabbccdd);
    call(*c,base,cb,229,{timer,0x12810,0,0,0,0,0,0x12818});
    assert(c->eax==0&&memory->Read32(0x12818)==0xaabbcc00);
    call(*c,base,cb,233,{timer,0,0});assert(c->eax==0);
    uint64_t instant=0;memory->Write(0x12820,&instant,8);
    call(*c,base,cb,233,{timer,0,0x12820});assert(c->eax==0x102);
    call(*c,base,cb,185,{timer,0x12818});assert(c->eax==0);
    call(*c,base,cb,187,{timer});assert(c->eax==0);
    call(*c,base,cb,189,{0x12824,0,1,0});assert(c->eax==0);
    auto signal_event=memory->Read32(0x12824);
    call(*c,base,cb,230,{signal_event,signal_event,0,0,0});assert(c->eax==0);
    call(*c,base,cb,233,{signal_event,0,0x12820});assert(c->eax==0x102);
    call(*c,base,cb,187,{signal_event});assert(c->eax==0);
    // A guest DirectSound stream can wait for packet completion without
    // DirectSoundDoWork, a renderer or another guest thread making calls.
    // Exercise real kernel dispatch, audio mixer and auto-reset event.
    assert(setenv("HULK_RENDERER","vulkan",1)==0);
    preview_host.enabled.store(true);
    call(*c,base,cb,kSoundCreate,{0,0x13000,0});assert(c->eax==0);
    const auto ds=memory->Read32(0x13000);
    const uint8_t stream_fmt[]={1,0,1,0,0x80,0xbb,0,0,0,0x77,1,0,2,0,16,0,0,0};
    memory->Write(0x13020,stream_fmt,sizeof(stream_fmt));
    const uint32_t desc[]={0,1,0x13020,0,0,0};
    memory->Write(0x13040,desc,sizeof(desc));
    c->ecx=0x13080;c->edx=0x13084;
    call(*c,base,cb,kSoundNewStream,{0x13040,0x13004});assert(c->eax==0);
    const auto stream=memory->Read32(0x13004);
    call(*c,base,cb,189,{0x13008,0,1,0});assert(c->eax==0);
    const auto audio_event=memory->Read32(0x13008);
    std::vector<int16_t> audio(4800,1000);
    memory->Write(0x14000,audio.data(),audio.size()*sizeof(int16_t));
    const uint32_t packet[]={0x14000,9600,0x1300c,0x13010,audio_event};
    memory->Write(0x13060,packet,sizeof(packet));
    call(*c,base,cb,kSoundStreamProcess,{stream,0x13060,0});assert(c->eax==0);
    assert(memory->Read32(0x13010)==0x8000000au);
    const int64_t audio_deadline=-20000000;
    memory->Write(0x13090,&audio_deadline,8);
    call(*c,base,cb,233,{audio_event,0,0x13090});
    assert(c->eax==0&&memory->Read32(0x1300c)==9600&&memory->Read32(0x13010)==0);
    call(*c,base,cb,233,{audio_event,0,0x12820});assert(c->eax==0x102);
    call(*c,base,cb,kSoundStreamRelease,{stream});assert(c->eax==0);
    call(*c,base,cb,kSoundReleaseDevice,{ds});assert(c->eax==0);
    call(*c,base,cb,187,{audio_event});assert(c->eax==0);
    preview_host.enabled.store(false);unsetenv("HULK_RENDERER");
    // Requests for non-recompiled executable images return the same
    // error as the upstream XAPI replacement instead of rebooting.
    const char launch[]="C:\\xboxdash.xbe";
    memory->Write(0x12700,launch,sizeof(launch));
    call(*c,base,cb,kXapiLaunchImage,{0x12700,0});assert(c->eax==2);
    call(*c,base,cb,kXapiLaunchImage,{0,0});assert(c->eax==2);
    {
        auto old=c->esp;c->esp-=4;memory->Write32(c->esp,0x123456);
        c->last_icall=0x003cf9b8;bool stopped=false;
        try{cb(*c,base,kMissingGuestEntry);}catch(const std::runtime_error&){stopped=true;}
        assert(stopped&&c->esp==old-4&&c->last_icall==0x003cf9b8);
        c->esp=old;
    }
    // Diagnostic stop must not pretend to allocate or pop the guest stack.
    {
        auto old=c->esp;
        c->esp-=32;
        memory->Write32(c->esp,0x266e1c);
        memory->Write32(c->esp+4,0x100);
        memory->Write32(c->esp+20,0x123456);
        memory->Write32(c->esp+24,2);
        memory->Write32(c->esp+28,0x100);
        bool stopped=false;
        try{cb(*c,base,kHulkAllocatorStop);}catch(const std::runtime_error&){stopped=true;}
        assert(stopped&&c->esp==old-32);
        c->esp=old;
    }
    // SHA-1 of "abc" and RFC 2202 HMAC-SHA1 vector, through the guest ABI.
    const uint8_t sha[]={0xa9,0x99,0x3e,0x36,0x47,0x06,0x81,0x6a,0xba,0x3e,0x25,0x71,0x78,0x50,0xc2,0x6c,0x9c,0xd0,0xd8,0x9d};
    const uint8_t mac[]={0xb6,0x17,0x31,0x86,0x55,0x05,0x72,0x64,0xe2,0x8b,0xc0,0xb6,0xfb,0x37,0x8c,0x8e,0xf1,0x46,0xbe,0x00};
    memory->Write(0x12000,"abc",3);
    call(*c,base,cb,335,{0x12100});
    call(*c,base,cb,336,{0x12100,0x12000,1});
    call(*c,base,cb,336,{0x12100,0x12001,2});
    call(*c,base,cb,337,{0x12100,0x12200});
    assert(std::memcmp(base+0x12200,sha,20)==0);
    uint8_t key[20];std::memset(key,0x0b,sizeof(key));
    memory->Write(0x12020,key,sizeof(key));memory->Write(0x12040,"Hi There",8);
    call(*c,base,cb,340,{0x12020,20,0x12040,3,0x12043,5,0x12220});
    assert(std::memcmp(base+0x12220,mac,20)==0);
    call(*c,base,cb,285,{0x12300,9,0xaabbccdd});
    assert(memory->Read32(0x12300)==0xaabbccdd && memory->Read32(0x12304)==0xaabbccdd && memory->Read32(0x12308)==0);
    call(*c,base,cb,269,{0x12300,12,0xaabbccdd});assert(c->eax==8);
    call(*c,base,cb,268,{0x12000,0x12000,3});assert(c->eax==3);
    call(*c,base,cb,268,{0x12000,0x12001,2});assert(c->eax==0);
    const char name[]="D:\\data.bin";
    memory->Write(0x10900,name,sizeof(name));
    call(*c,base,cb,289,{0x10940,0x10900});
    memory->Write32(0x10950,0);memory->Write32(0x10954,0x10940);
    memory->Write32(0x10958,0);
    call(*c,base,cb,202,{0x10960,0x80000000,0x10950,0x10968,0,0x40});
    assert(c->eax==0);
    auto file=memory->Read32(0x10960);
    // Real completion FIFO and actual disc read through class 30.
    call(*c,base,cb,191,{0x12e00,0,0,0});assert(c->eax==0);
    auto port=memory->Read32(0x12e00);
    const uint64_t io_poll=0;memory->Write(0x12e20,&io_poll,8);
    call(*c,base,cb,223,{port,0x12e04,0x12e08,0x12e10,0x12e20});assert(c->eax==0x102);
    call(*c,base,cb,227,{port,0x111,0x222,0xc0000011u,7});assert(c->eax==0);
    call(*c,base,cb,227,{port,0x333,0x444,0,9});assert(c->eax==0);
    call(*c,base,cb,223,{port,0x12e04,0x12e08,0x12e10,0x12e20});
    assert(c->eax==0&&memory->Read32(0x12e04)==0x111&&memory->Read32(0x12e08)==0x222&&memory->Read32(0x12e10)==0xc0000011u&&memory->Read32(0x12e14)==7);
    call(*c,base,cb,223,{port,0x12e04,0x12e08,0x12e10,0x12e20});
    assert(c->eax==0&&memory->Read32(0x12e04)==0x333&&memory->Read32(0x12e14)==9);
    memory->Write32(0x12e30,port);memory->Write32(0x12e34,0x9876);
    call(*c,base,cb,226,{file,0x10968,0x12e30,8,30});assert(c->eax==0);
    call(*c,base,cb,219,{file,0,0,0x1234,0x10968,0x10980,4,0x12e20});
    assert(c->eax==0&&memory->Read32(0x10980)==0x6b6c7548);
    call(*c,base,cb,223,{port,0x12e04,0x12e08,0x12e10,0x12e20});
    assert(c->eax==0&&memory->Read32(0x12e04)==0x9876&&memory->Read32(0x12e08)==0x1234&&memory->Read32(0x12e10)==0&&memory->Read32(0x12e14)==4);
    call(*c,base,cb,226,{file,0x10968,0x12e20,8,14});assert(c->eax==0);
    call(*c,base,cb,187,{port});assert(c->eax==0);
    call(*c,base,cb,227,{port,0,0,0,0});assert(c->eax==0xc0000008u);
    call(*c,base,cb,210,{0x10950,0x12c00});assert(c->eax==0);
    assert(memory->Read32(0x12c28)==4&&memory->Read32(0x12c30)==1);
    call(*c,base,cb,198,{file,0x10968});assert(c->eax==0&&memory->Read32(0x10968)==0);
    call(*c,base,cb,197,{file,0x12c40,0});assert(c->eax==0);
    auto alias_file=memory->Read32(0x12c40);assert(alias_file!=file);
    call(*c,base,cb,219,{file,0,0,0,0x10968,0x10980,4,0});
    assert(c->eax==0 && memory->Read32(0x10980)==0x6b6c7548);
    call(*c,base,cb,211,{file,0x10968,0x10990,24,5});
    assert(c->eax==0 && memory->Read32(0x10998)==4);
    call(*c,base,cb,219,{alias_file,0,0,0,0x10968,0x10980,4,0});
    assert(c->eax==0xc0000011u);
    call(*c,base,cb,187,{file});assert(c->eax==0);
    uint64_t rewind=0;memory->Write(0x12c48,&rewind,8);
    call(*c,base,cb,226,{alias_file,0x10968,0x12c48,8,14});assert(c->eax==0);
    call(*c,base,cb,219,{alias_file,0,0,0,0x10968,0x10980,4,0});
    assert(c->eax==0&&memory->Read32(0x10980)==0x6b6c7548);
    call(*c,base,cb,187,{alias_file});assert(c->eax==0);
    // Open the actual disc directory, then use its real handle to open a
    // relative asset. Exercise the access masks observed on RP6.
    const char disc_name[]="\\Device\\CdRom0";
    memory->Write(0x10900,disc_name,sizeof(disc_name));
    call(*c,base,cb,289,{0x10940,0x10900});
    call(*c,base,cb,202,{0x10960,0x00100001,0x10950,0x10968,1,0x21});
    assert(c->eax==0);
    const auto disc=memory->Read32(0x10960);
    call(*c,base,cb,211,{disc,0x10968,0x10990,24,5});
    assert(c->eax==0&&memory->Read32(0x109a4)==0x100);
    const char relative[]="data.bin";
    memory->Write(0x10900,relative,sizeof(relative));
    call(*c,base,cb,289,{0x10940,0x10900});
    memory->Write32(0x10950,disc);
    call(*c,base,cb,190,{0x10960,0x80100080,0x10950,0x10968,0,0,1,1,0x60});
    assert(c->eax==0);
    const auto relative_file=memory->Read32(0x10960);
    call(*c,base,cb,219,{relative_file,0,0,0,0x10968,0x10980,4,0});
    assert(c->eax==0&&memory->Read32(0x10980)==0x6b6c7548);
    call(*c,base,cb,187,{relative_file});assert(c->eax==0);
    call(*c,base,cb,190,{0x10960,0x40000000,0x10950,0x10968,0,0,1,1,0x60});
    assert(c->eax==0xc0000022u);
    call(*c,base,cb,202,{0x10960,0x00100001,0x10950,0x10968,1,0x1000});
    assert(c->eax==0xc0000022u);
    const char relative_escape[]="..\\outside";
    memory->Write(0x10900,relative_escape,sizeof(relative_escape));
    call(*c,base,cb,289,{0x10940,0x10900});
    call(*c,base,cb,202,{0x10960,0x80000000,0x10950,0x10968,1,0x40});
    assert(c->eax==0xc0000034u);
    call(*c,base,cb,187,{disc});assert(c->eax==0);
    memory->Write32(0x10950,0);
    // Actual RP6 calls use the DOS namespace pseudo-handle, not a
    // directory descriptor. Exercise the observed flags and masks.
    constexpr uint32_t dos_root=0xfffffffdu;
    const char dos_disc[]="D:\\";
    memory->Write(0x10900,dos_disc,sizeof(dos_disc));
    call(*c,base,cb,289,{0x10940,0x10900});
    memory->Write32(0x10950,dos_root);
    call(*c,base,cb,202,{0x10960,0x00100001,0x10950,0x10968,1,0x00800021});
    assert(c->eax==0);
    auto optical=memory->Read32(0x10960);
    call(*c,base,cb,218,{optical,0x10968,0x12c00,24,3});
    assert(c->eax==0&&memory->Read32(0x12c00)==2&&memory->Read32(0x12c08)==0);
    assert(memory->Read32(0x12c10)==1&&memory->Read32(0x12c14)==2048);
    call(*c,base,cb,218,{optical,0x10968,0x12c00,32,7});
    assert(c->eax==0&&memory->Read32(0x12c10)==0&&memory->Read32(0x12c18)==1&&memory->Read32(0x12c1c)==2048);
    const char pattern[]="*.txt";
    memory->Write(0x12d00,pattern,sizeof(pattern));
    call(*c,base,cb,289,{0x12d40,0x12d00});
    call(*c,base,cb,207,{optical,0,0,0,0x10968,0x12c00,64,1,0x12d40,1});
    assert(c->eax==0xc0000023u); // retry must not lose the entry
    call(*c,base,cb,207,{optical,0,0,0,0x10968,0x12c00,256,1,0,0});
    assert(c->eax==0&&memory->Read32(0x12c3c)==8&&memory->Read32(0x12c28)==4);
    assert(std::memcmp(base+0x12c40,"RCFS.TXT",8)==0);
    call(*c,base,cb,207,{optical,0,0,0,0x10968,0x12c00,256,1,0,0});
    assert(c->eax==0x80000006u);
    call(*c,base,cb,207,{optical,0,0,0,0x10968,0x12c00,256,1,0,1});
    assert(c->eax==0&&std::memcmp(base+0x12c40,"DATA.BIN",8)==0);
    call(*c,base,cb,207,{optical,0,0,0,0x10968,0x12c00,256,1,0,0});
    assert(c->eax==0&&std::memcmp(base+0x12c40,"RCFS.TXT",8)==0);
    call(*c,base,cb,207,{optical,0,0,0,0x10968,0x12c00,256,1,0,0});
    assert(c->eax==0x80000006u); // symlink not listed
    call(*c,base,cb,187,{optical});assert(c->eax==0);
    const char dos_file[]="D:\\rcfs.txt";
    memory->Write(0x10900,dos_file,sizeof(dos_file));
    call(*c,base,cb,289,{0x10940,0x10900});
    call(*c,base,cb,190,{0x10960,0x80100080,0x10950,0x10968,0,0,1,1,0x60});
    assert(c->eax==0);
    auto manifest=memory->Read32(0x10960);
    call(*c,base,cb,219,{manifest,0,0,0,0x10968,0x10980,4,0});
    assert(c->eax==0&&memory->Read32(0x10980)==0x54534554);
    call(*c,base,cb,187,{manifest});assert(c->eax==0);
    const char missing_args[]="D:\\args.txt";
    memory->Write(0x10900,missing_args,sizeof(missing_args));
    call(*c,base,cb,289,{0x10940,0x10900});
    call(*c,base,cb,190,{0x10960,0x80100080,0x10950,0x10968,0,0,1,1,0x60});
    assert(c->eax==0xc0000034u);
    const char other_drive[]="C:\\rcfs.txt";
    memory->Write(0x10900,other_drive,sizeof(other_drive));
    call(*c,base,cb,289,{0x10940,0x10900});
    call(*c,base,cb,202,{0x10960,0x80000000,0x10950,0x10968,1,0x40});
    assert(c->eax==0xc0000034u);
    const char partition[]="\\Device\\Harddisk0\\partition1\\";
    memory->Write(0x10900,partition,sizeof(partition));
    call(*c,base,cb,289,{0x10940,0x10900});
    call(*c,base,cb,202,{0x10960,0x00100001,0x10950,0x10968,1,0x00800021});
    assert(c->eax==0xc0000034u); // Not part of DOS namespace.
    memory->Write32(0x10950,0);
    call(*c,base,cb,202,{0x10960,0x00100001,0x10950,0x10968,1,0x00800021});
    assert(c->eax==0);
    auto hdd=memory->Read32(0x10960);
    // Query actual backing filesystem capacity via the original Xbox ABI.
    call(*c,base,cb,218,{hdd,0x10968,0x12c00,24,3});
    assert(c->eax==0&&memory->Read32(0x1096c)==24);
    uint64_t total_units=0,available_units=0;
    memory->Read(0x12c00,&total_units,8);memory->Read(0x12c08,&available_units,8);
    assert(total_units>0&&available_units<=total_units);
    assert(memory->Read32(0x12c10)==32&&memory->Read32(0x12c14)==512);
    call(*c,base,cb,218,{hdd,0x10968,0x12c00,32,7});
    assert(c->eax==0&&memory->Read32(0x1096c)==32&&memory->Read32(0x12c18)==32&&memory->Read32(0x12c1c)==512);
    call(*c,base,cb,218,{hdd,0x10968,0x12c00,8,4});
    assert(c->eax==0&&memory->Read32(0x12c00)==7&&memory->Read32(0x12c04)==2);
    call(*c,base,cb,218,{hdd,0x10968,0x12c00,23,3});
    assert(c->eax==0xc0000023u&&memory->Read32(0x1096c)==0);
    call(*c,base,cb,218,{hdd,0x10968,0x12c00,24,99});
    assert(c->eax==0xc0000003u);
    call(*c,base,cb,218,{0xffffffffu,0x10968,0x12c00,24,3});
    assert(c->eax==0xc0000008u);
    memory->Write32(0x10950,hdd);
    memory->Write(0x10900,relative,sizeof(relative));
    call(*c,base,cb,289,{0x10940,0x10900});
    call(*c,base,cb,202,{0x10960,0x80000000,0x10950,0x10968,1,0x40});
    assert(c->eax==0xc0000034u); // Disc assets cannot appear on empty HDD.
    call(*c,base,cb,187,{hdd});assert(c->eax==0);
    const char title_dir[]="\\Device\\Harddisk0\\partition1\\TDATA\\56550039";
    memory->Write32(0x10950,0);
    memory->Write(0x10900,title_dir,sizeof(title_dir));
    call(*c,base,cb,289,{0x10940,0x10900});
    call(*c,base,cb,190,{0x10960,0x00120117,0x10950,0x10968,0,0,0,3,0x00004021});
    assert(c->eax==0&&memory->Read32(0x1096c)==1);
    auto title_handle=memory->Read32(0x10960);
    call(*c,base,cb,211,{title_handle,0x10968,0x12c00,24,5});
    assert(c->eax==0&&memory->Read32(0x12c14)==0x100);
    call(*c,base,cb,187,{title_handle});assert(c->eax==0);
    const char disc_title[]="\\Device\\CdRom0\\TDATA\\56550039";
    memory->Write(0x10900,disc_title,sizeof(disc_title));
    call(*c,base,cb,289,{0x10940,0x10900});
    call(*c,base,cb,190,{0x10960,0x00120117,0x10950,0x10968,0,0,0,3,0x00004021});
    assert(c->eax==0xc0000022u);
    const char fake_title[]="\\Device\\Harddisk0\\partition1\\UDATA\\56550039";
    memory->Write(0x10900,fake_title,sizeof(fake_title));
    call(*c,base,cb,289,{0x10940,0x10900});
    call(*c,base,cb,190,{0x10960,0x00120117,0x10950,0x10968,0,0,0,3,0x00004021});
    assert(c->eax==0);
    call(*c,base,cb,187,{memory->Read32(0x10960)});assert(c->eax==0);
    const char metadata[]="\\Device\\Harddisk0\\partition1\\UDATA\\56550039\\TitleMeta.xbx";
    memory->Write(0x10900,metadata,sizeof(metadata));
    call(*c,base,cb,289,{0x10940,0x10900});
    call(*c,base,cb,190,{0x10960,0x40100000,0x10950,0x10968,0,0,0,3,0x22});
    assert(c->eax==0&&memory->Read32(0x1096c)==2);
    auto meta=memory->Read32(0x10960);
    memory->Write32(0x10980,0x12345678);
    call(*c,base,cb,236,{meta,0,0,0,0x10968,0x10980,4,0});
    assert(c->eax==0&&memory->Read32(0x1096c)==4);
    const uint64_t too_far=65536;
    memory->Write(0x12c00,&too_far,8);
    call(*c,base,cb,236,{meta,0,0,0,0x10968,0x10980,4,0x12c00});
    assert(c->eax==0xc000000du);
    call(*c,base,cb,198,{meta,0x10968});assert(c->eax==0);
    call(*c,base,cb,187,{meta});assert(c->eax==0);
    call(*c,base,cb,190,{0x10960,0x40100000,0x10950,0x10968,0,0,0,3,0x22});
    assert(c->eax==0&&memory->Read32(0x1096c)==1);
    call(*c,base,cb,187,{memory->Read32(0x10960)});assert(c->eax==0);
    const char title_image[]="\\Device\\Harddisk0\\partition1\\UDATA\\56550039\\TitleImage.xbx";
    memory->Write(0x10900,title_image,sizeof(title_image));
    call(*c,base,cb,289,{0x10940,0x10900});
    call(*c,base,cb,190,{0x10960,0x40100000,0x10950,0x10968,0,0,0,3,0x22});
    assert(c->eax==0&&memory->Read32(0x1096c)==2);
    auto image_handle=memory->Read32(0x10960);
    memory->Write32(0x10980,0x76543210);
    call(*c,base,cb,236,{image_handle,0,0,0,0x10968,0x10980,4,0});
    assert(c->eax==0&&memory->Read32(0x1096c)==4);
    call(*c,base,cb,187,{image_handle});assert(c->eax==0);
    const char save_image[]="\\Device\\Harddisk0\\partition1\\UDATA\\56550039\\SaveImage.xbx";
    memory->Write(0x10900,save_image,sizeof(save_image));
    call(*c,base,cb,289,{0x10940,0x10900});
    call(*c,base,cb,190,{0x10960,0x40100000,0x10950,0x10968,0,0,0,3,0x22});
    assert(c->eax==0&&memory->Read32(0x1096c)==2);
    auto save_handle=memory->Read32(0x10960);
    memory->Write32(0x10980,0x13579bdf);
    call(*c,base,cb,236,{save_handle,0,0,0,0x10968,0x10980,4,0});
    assert(c->eax==0&&memory->Read32(0x1096c)==4);
    call(*c,base,cb,187,{save_handle});assert(c->eax==0);
    // Guest-created DOS aliases map only to selected Xbox device roots.
    const char link_name[]="\\??\\Q:";
    const char link_target[]="\\Device\\CdRom0";
    memory->Write(0x10900,link_name,sizeof(link_name));
    memory->Write(0x12d00,link_target,sizeof(link_target));
    call(*c,base,cb,289,{0x10940,0x10900});
    call(*c,base,cb,289,{0x12d40,0x12d00});
    call(*c,base,cb,67,{0x10940,0x12d40});assert(c->eax==0);
    memory->Write32(0x10950,0);
    call(*c,base,cb,203,{0x10960,0x10950});assert(c->eax==0);
    auto link=memory->Read32(0x10960);
    memory->Write32(0x12d50,64u<<16);memory->Write32(0x12d54,0x12d80);
    call(*c,base,cb,215,{link,0x12d50,0x12d58});assert(c->eax==0);
    assert(memory->Read32(0x12d58)==sizeof(link_target)-1);
    assert(std::memcmp(base+0x12d80,link_target,sizeof(link_target)-1)==0);
    call(*c,base,cb,187,{link});assert(c->eax==0);
    const char alias_path[]="Q:\\DATA.BIN";
    memory->Write(0x10900,alias_path,sizeof(alias_path));
    call(*c,base,cb,289,{0x10940,0x10900});
    memory->Write32(0x10950,dos_root);
    call(*c,base,cb,202,{0x10960,0x80000000,0x10950,0x10968,1,0x40});
    assert(c->eax==0);
    auto alias_handle=memory->Read32(0x10960);
    call(*c,base,cb,236,{alias_handle,0,0,0,0x10968,0x10980,4,0});
    assert(c->eax==0xc0000022u);
    call(*c,base,cb,219,{alias_handle,0,0,0,0x10968,0x10980,4,0});
    assert(c->eax==0&&memory->Read32(0x10980)==0x6b6c7548);
    call(*c,base,cb,187,{alias_handle});assert(c->eax==0);
    memory->Write(0x10900,link_name,sizeof(link_name));
    call(*c,base,cb,289,{0x10940,0x10900});
    call(*c,base,cb,69,{0x10940});assert(c->eax==0);
    call(*c,base,cb,69,{0x10940});assert(c->eax==0xc0000034u);
    const char invalid_target[]="\\Device\\CdRom0\\..\\outside";
    memory->Write(0x12d00,invalid_target,sizeof(invalid_target));
    call(*c,base,cb,289,{0x12d40,0x12d00});
    call(*c,base,cb,67,{0x10940,0x12d40});assert(c->eax==0xc000000du);
    memory->Write32(0x10950,dos_root);
    const char escape[]="D:\\..\\outside";
    memory->Write(0x10900,escape,sizeof(escape));
    call(*c,base,cb,289,{0x10940,0x10900});
    call(*c,base,cb,202,{0x10960,0x80000000,0x10950,0x10968,0,0x40});
    assert(c->eax==0xc0000034u);
    memory->Write32(0x10950,0);
    memory->Write32(0x12800,35);
    call(*c,base,cb,181,{0x12800});assert(c->eax==0xc000000du);
    memory->Write32(0x12800,36);
    call(*c,base,cb,181,{0x12800});assert(c->eax==0&&memory->Read32(0x12804)==16384);
    auto available=memory->Read32(0x12808);
    call(*c,base,cb,166,{0x1000,0x100000,0x1fffff,0x10000,4});
    auto physical=c->eax;
    assert(physical>=0x80100000 && physical<0x80200000 && physical%0x10000==0);
    call(*c,base,cb,181,{0x12800});assert(c->eax==0&&memory->Read32(0x12808)==available-memory->PageSize()/4096);
    memory->Write32(physical,0xaabbccdd);
    auto alias=physical-0x80000000u+0xf0000000u;
    assert(memory->Read32(alias)==0xaabbccdd);
    memory->Write32(alias,0x11223344);
    assert(memory->Read32(physical)==0x11223344);
    call(*c,base,cb,173,{alias});assert(c->eax==physical-0x80000000u);
    call(*c,base,cb,173,{physical});
    assert(c->eax==physical-0x80000000);
    call(*c,base,cb,178,{physical,0x1000,1});
    call(*c,base,cb,176,{physical-0x80000000,0});
    call(*c,base,cb,176,{physical-0x80000000,1});
    call(*c,base,cb,175,{physical,0x1000,0});
    call(*c,base,cb,175,{physical,0x1000,1});
    call(*c,base,cb,179,{physical});assert(c->eax==4);
    call(*c,base,cb,174,{physical});assert(c->eax==1);
    call(*c,base,cb,171,{physical});
    assert(!memory->IsCommitted(physical,1)&&!memory->IsCommitted(alias,1));
    call(*c,base,cb,166,{0x1000,0x100000,0x1fffff,0x10000,0x404});
    assert(c->eax==physical&&memory->Read32(alias)==0);
    call(*c,base,cb,179,{alias});assert(c->eax==0x404);
    call(*c,base,cb,171,{alias});assert(!memory->IsCommitted(physical,1));
    call(*c,base,cb,174,{physical});assert(c->eax==0);
    call(*c,base,cb,179,{physical});assert(c->eax==0);
    call(*c,base,cb,167,{5000,4});auto sys=c->eax;
    assert(sys&&sys%4096==0&&memory->Read32(sys)==0);
    call(*c,base,cb,180,{sys});assert(c->eax==8192);
    memory->Write32(sys,0xdeadbeef);
    call(*c,base,cb,172,{sys,5000});assert(c->eax==2);
    call(*c,base,cb,167,{5000,4});assert(c->eax==sys&&memory->Read32(sys)==0);
    call(*c,base,cb,172,{sys,5000});assert(c->eax==2);
    call(*c,base,cb,166,{0x1000,0x100000,0x1fffff,0x10000,4});
    assert(c->eax==physical && memory->Read32(physical)==0);
    call(*c,base,cb,171,{physical});
    memory->Write32(0x10800,0);memory->Write32(0x10804,0x2000);
    call(*c,base,cb,184,{0x10800,0,0x10804,0x2000,4});
    assert(c->eax==0);
    auto va=memory->Read32(0x10800);
    assert(va==0x10000000 && !memory->IsCommitted(va,1));
    call(*c,base,cb,217,{va,0x10820});
    assert(c->eax==0 && memory->Read32(0x10830)==0x2000);
    memory->Write32(0x10804,0x1000);
    call(*c,base,cb,184,{0x10800,0,0x10804,0x1000,4});
    assert(c->eax==0 && memory->IsCommitted(va,4));
    call(*c,base,cb,181,{0x12800});
    assert(c->eax==0&&memory->Read32(0x1280c)>=4096&&memory->Read32(0x12810)==0x10000);
    memory->Write32(va,0x12345678);
    call(*c,base,cb,180,{va});
    assert(c->eax==0x10000);
    call(*c,base,cb,199,{0x10800,0x10804,0x4000});
    assert(c->eax==0 && !memory->IsCommitted(va,1));
    call(*c,base,cb,184,{0x10800,0,0x10804,0x1000,4});
    assert(c->eax==0 && memory->Read32(va)==0);
    memory->Write32(0x10804,0);
    call(*c,base,cb,199,{0x10800,0x10804,0x8000});
    assert(c->eax==0 && !memory->IsCommitted(va,1));
    call(*c,base,cb,217,{va,0x10820});
    assert(c->eax==0 && memory->Read32(0x10830)==0x10000);
    // Top-down allocation, NOZERO modifier, inaccessible reserve,
    // and zero-bit constraint on the returned address.
    memory->Write32(0x10800,0);memory->Write32(0x10804,0x1000);
    call(*c,base,cb,184,{0x10800,0,0x10804,0x102000,1});
    assert(c->eax==0&&memory->Read32(0x10800)==0x2fff0000&&!memory->IsCommitted(0x2fff0000,1));
    memory->Write32(0x10804,0x1000);
    call(*c,base,cb,184,{0x10800,0,0x10804,0x801000,4});
    assert(c->eax==0&&memory->Read32(0x2fff0000)==0);
    memory->Write32(0x10804,0);
    call(*c,base,cb,199,{0x10800,0x10804,0x8000});assert(c->eax==0);
    memory->Write32(0x10800,0);memory->Write32(0x10804,0x1000);
    call(*c,base,cb,184,{0x10800,3,0x10804,0x103000,4});
    assert(c->eax==0&&memory->Read32(0x10800)==0x1fff0000);
    memory->Write32(0x10804,0);
    call(*c,base,cb,199,{0x10800,0x10804,0x8000});assert(c->eax==0);
    memory->Write32(0x10800,0);memory->Write32(0x10804,0x1000);
    call(*c,base,cb,184,{0x10800,4,0x10804,0x3000,4});assert(c->eax==0xc0000017u);
    memory->Write(0x10300,"Hulk",5);
    memory->Write(0x10310,"hULK",5);
    call(*c,base,cb,289,{0x10400,0x10300});
    call(*c,base,cb,289,{0x10408,0x10310});
    call(*c,base,cb,279,{0x10400,0x10408,1});
    assert(c->eax==1);
    call(*c,base,cb,279,{0x10400,0x10408,0});
    assert(c->eax==0);
    call(*c,base,cb,189,{0x10110,0,1,0});
    assert(c->eax==0);
    auto ev=memory->Read32(0x10110);
    call(*c,base,cb,246,{ev,0x10c00,0x10b00});
    assert(c->eax==0 && memory->Read32(0x10b00)!=0);
    call(*c,base,cb,246,{ev,0x10d00,0x10b00});
    assert(c->eax==0xc0000024u);
    memory->Write32(0x10118,0);memory->Write32(0x1011c,0);
    call(*c,base,cb,233,{ev,0,0x10118});
    assert(c->eax==0x102);
    call(*c,base,cb,225,{ev,0x10114});
    assert(c->eax==0 && memory->Read32(0x10114)==0);
    call(*c,base,cb,233,{ev,0,0x10118});
    assert(c->eax==0);
    call(*c,base,cb,233,{ev,0,0x10118});
    assert(c->eax==0x102);
    call(*c,base,cb,187,{ev});
    assert(c->eax==0);
    call(*c,base,cb,233,{ev,0,0x10118});
    assert(c->eax==0xc0000008u);
    // Mutant ownership, recursive waits, signal state, duplicate handle and release.
    call(*c,base,cb,192,{0x10a00,0,1});assert(c->eax==0);
    auto mutant=memory->Read32(0x10a00);
    call(*c,base,cb,246,{mutant,0,0x10a04});assert(c->eax==0);
    auto mutant_body=memory->Read32(0x10a04);
    assert(memory->Read32(mutant_body+4)==0);
    call(*c,base,cb,233,{mutant,0,0x10118});assert(c->eax==0);
    assert(memory->Read32(mutant_body+4)==0xffffffffu);
    call(*c,base,cb,197,{mutant,0x10a08,0});assert(c->eax==0);
    auto duplicate=memory->Read32(0x10a08);
    call(*c,base,cb,221,{duplicate,0x10a0c});assert(c->eax==0);
    assert(memory->Read32(0x10a0c)==0xffffffffu);
    call(*c,base,cb,221,{mutant,0x10a0c});assert(c->eax==0);
    assert(memory->Read32(0x10a0c)==0&&memory->Read32(mutant_body+4)==1);
    call(*c,base,cb,221,{mutant,0});assert(c->eax==0xc0000046u);
    call(*c,base,cb,225,{mutant,0});assert(c->eax==0xc0000008u);
    call(*c,base,cb,233,{mutant,0,0x10118});assert(c->eax==0);
    call(*c,base,cb,230,{mutant,mutant,0,0,0x10118});assert(c->eax==0);
    call(*c,base,cb,221,{mutant,0});assert(c->eax==0);
    c->ecx=mutant_body;call(*c,base,cb,250,{});
    call(*c,base,cb,187,{duplicate});call(*c,base,cb,187,{mutant});
    call(*c,base,cb,193,{0x10a00,0,0,2});
    assert(c->eax==0);
    auto sem=memory->Read32(0x10a00);
    call(*c,base,cb,222,{sem,2,0x10a04});
    assert(c->eax==0 && memory->Read32(0x10a04)==0);
    call(*c,base,cb,222,{sem,1,0});
    assert(c->eax==0xc0000047u);
    call(*c,base,cb,189,{0x10a08,0,1,0});
    auto ev2=memory->Read32(0x10a08);
    memory->Write32(0x10a10,ev2);
    memory->Write32(0x10a14,sem);
    call(*c,base,cb,235,{2,0x10a10,0,0,0,0x10118});
    assert(c->eax==0x102);
    call(*c,base,cb,235,{2,0x10a10,1,0,0,0x10118});
    assert(c->eax==1);
    call(*c,base,cb,225,{ev2,0});
    call(*c,base,cb,235,{2,0x10a10,0,0,0,0x10118});
    assert(c->eax==0);
    call(*c,base,cb,235,{2,0x10a10,1,0,0,0x10118});
    assert(c->eax==0x102);
    call(*c,base,cb,187,{sem});
    call(*c,base,cb,187,{ev2});
    call(*c,base,cb,291,{0x10500});
    call(*c,base,cb,277,{0x10500});
    call(*c,base,cb,277,{0x10500});
    assert(memory->Read32(0x10514)==2);
    call(*c,base,cb,294,{0x10500});
    call(*c,base,cb,294,{0x10500});
    assert(memory->Read32(0x10510)==0xffffffff);
    // Zero-initialized CRT section, then a section initialized in guest code.
    call(*c,base,cb,277,{0x10540});
    assert(memory->Read32(0x10558)==0x10700);
    call(*c,base,cb,294,{0x10540});
    memory->Write32(0x10580,0x00040001);
    memory->Write32(0x10588,0x10588);
    memory->Write32(0x1058c,0x10588);
    memory->Write32(0x10590,0xffffffff);
    call(*c,base,cb,277,{0x10580});
    call(*c,base,cb,255,{0x10100,0,0x100000,24,0x10104,0x3000,0x1234,1,0,0x2000});
    assert(c->eax==0 && ran==0);
    const auto h=memory->Read32(0x10100);
    assert(h!=memory->Read32(0x10104));
    call(*c,base,cb,246,{h,0,0x10f04});assert(c->eax==0);
    auto child_body=memory->Read32(0x10f04);
    call(*c,base,cb,143,{child_body,5});assert(c->eax==0);
    call(*c,base,cb,124,{child_body});assert(c->eax==5);
    c->ecx=child_body;call(*c,base,cb,250,{});
    call(*c,base,cb,231,{h,0x10108});
    assert(memory->Read32(0x10108)==1);
    call(*c,base,cb,224,{h,0x10108});
    assert(memory->Read32(0x10108)==2 && ran==0);
    call(*c,base,cb,224,{h,0x10108});
    assert(memory->Read32(0x10108)==1);
    call(*c,base,cb,224,{0xdead,0});
    assert(c->eax==0xc0000008u);
    call(*c,base,cb,294,{0x10580});
    call(*c,base,cb,233,{h,0,0});
    assert(c->eax==0 && ran==1);
    return 0;
}
}
// 60 fps option: the pacing byte is set only when the instruction that
// reads it is exactly mov cl,[0x005554A0] at 0x0031B198.
static void TestFramePace(){
    using namespace hulkpocket;
    XboxGuestAddressSpace mem;
    auto flag=[&]{uint8_t v=0xff;mem.Read(kFramePaceFlag,&v,1);return v;};
    auto set_flag=[&](uint8_t v){mem.Write(kFramePaceFlag,&v,1);};
    assert(ForceSixtyFps(mem)==FramePaceResult::NotResident);
    mem.Commit(0x0031B000,0x1000);mem.Commit(0x00555000,0x1000);
    assert(ForceSixtyFps(mem)==FramePaceResult::CodeMismatch&&flag()==0);
    mem.Write(kFramePaceRead,kFramePaceReadBytes.data(),kFramePaceReadBytes.size());
    assert(ForceSixtyFps(mem)==FramePaceResult::Applied&&flag()==1);
    const uint8_t other=0x8B;mem.Write(kFramePaceRead,&other,1);set_flag(0);
    assert(ForceSixtyFps(mem)==FramePaceResult::CodeMismatch&&flag()==0);
    std::puts("Title display options (widescreen flag, 60 fps pacing guard) passed");
}
int main() {
    TestFramePace();
    XboxGuestAddressSpace mem;
    InitializeXboxKernelPhysicalRegion(mem);
    {
        XbePhysicalMemory physical(mem);
        assert(physical.Persist(0x80010000,4096,true));
        assert(physical.IsPersistent(0x80010001));
        assert(physical.Persist(0x80010000,4096,false));
        assert(!physical.IsPersistent(0x80010000));
        assert(!physical.Persist(0x84000000,4096,true));
        auto a=physical.Allocate(4096,0x100000,0x3ffffff,4096);
        assert(a&&physical.Persist(a,4096,true)&&physical.IsPersistent(a));
        assert(physical.Free(a)&&!physical.IsPersistent(a));
    }
    memory=&mem;
    mem.Commit(0x10000,0x10000);
    {
        // Title signature keys (RP6 e30b7b4: XCalculateSignatureBegin read the
        // unbound XboxSignatureKey guard page). Synthetic header and
        // certificate; keys are derived with the public local key.
        constexpr uint32_t image=0x1A000,cert=0x1A400,keys=0x1A800;
        mem.Write32(image+0x118,cert);mem.Write32(cert,0x1D0);
        for(uint32_t i=0;i<0x110;++i)mem.Write(cert+0xC0+i,"\x5a",1);
        mem.Write(cert+0xD0+16*3,"\x11",1);
        HulkKernelDataRegistry key_registry;
        RegisterTitleSignatureKeys(mem,key_registry,keys,image);
        assert(key_registry.Resolve(325).guest_data==keys&&key_registry.Resolve(354).guest_data==keys+16);
        assert(!key_registry.Resolve(323).guest_data); // XboxHDKey stays unbound (guarded)
        std::array<uint8_t,16> sig{};std::array<uint8_t,20> expect{};
        const std::array<uint8_t,16> raw=[]{std::array<uint8_t,16> r{};r.fill(0x5a);return r;}();
        crypto::Hmac(kHulkPocketLocalCertificateKey.data(),16,raw.data(),16,nullptr,0,expect.data());
        mem.Read(keys,sig.data(),16);
        assert(std::memcmp(sig.data(),expect.data(),16)==0&&std::memcmp(sig.data(),raw.data(),16)!=0);
        std::array<uint8_t,16> alt0{},alt3{};mem.Read(keys+16,alt0.data(),16);mem.Read(keys+16+48,alt3.data(),16);
        assert(alt0==sig&&alt3!=sig); // same input -> same key; a different input -> different key
        mem.Write32(cert,0x100);HulkKernelDataRegistry short_registry;bool rejected=false;
        try{RegisterTitleSignatureKeys(mem,short_registry,keys,image);}catch(const std::invalid_argument&){rejected=true;}
        assert(rejected&&!short_registry.Resolve(325).guest_data);
        for(uint32_t a=image;a<keys+0x200;a+=4)mem.Write32(a,0);
    }
    {
        HulkKernelDataRegistry clock_registry;
        HulkKernelClock clock(mem,clock_registry,0x12900,10000);
        HulkKernelClockPump pump(mem,&clock);
        auto* tick=reinterpret_cast<uint32_t*>(mem.Base()+0x12900);
        auto before=__atomic_load_n(tick,__ATOMIC_RELAXED);
        auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
        // No kernel calls in this loop: the guest tick must still advance.
        while(__atomic_load_n(tick,__ATOMIC_RELAXED)==before&&std::chrono::steady_clock::now()<deadline)
            std::this_thread::yield();
        assert(__atomic_load_n(tick,__ATOMIC_RELAXED)>before);
    }
    mem.Write32(0x10200,0xdeadbeef);
    XbeTlsTemplate tls{0x10200,0x10204,0,0,4,0};
    X86Context cpu{};
    cpu.esp=0x1fff0; cpu.thread_handle=0x10; cpu.fs_base=0x10600;
    mem.Write32(0x10628,0x10700);
    char dir[]="/tmp/hulk-disc-XXXXXX";
    assert(mkdtemp(dir));
    std::string path=std::string(dir)+"/DATA.BIN";
    int fd=open(path.c_str(),O_CREAT|O_WRONLY|O_EXCL,0600);
    assert(fd>=0 && write(fd,"Hulk",4)==4);
    close(fd);
    std::string manifest_path=std::string(dir)+"/RCFS.TXT";
    fd=open(manifest_path.c_str(),O_CREAT|O_WRONLY|O_EXCL,0600);
    assert(fd>=0&&write(fd,"TEST",4)==4);close(fd);
    std::string symlink_path=std::string(dir)+"/OUTSIDE.TXT";
    assert(symlink("/etc/passwd",symlink_path.c_str())==0);
    char partition_dir[]="/tmp/hulk-partition1-XXXXXX";
    assert(mkdtemp(partition_dir));
    const std::string tdata=std::string(partition_dir)+"/TDATA";
    const std::string title_dir=tdata+"/56550039";
    const std::string udata=std::string(partition_dir)+"/UDATA";
    assert(mkdir(tdata.c_str(),0700)==0&&mkdir(title_dir.c_str(),0700)==0);
    assert(mkdir(udata.c_str(),0700)==0);
    const std::string fake_title=udata+"/56550039";
    assert(mkdir(fake_title.c_str(),0700)==0);
    HulkKernelDataRegistry registry;
    RegisterDispatcherObjectTypes(mem,registry,0x10c00);
    XbeKernelSession session(mem,0x09000000,0x01000000,tls,nullptr,dir,&registry,0,partition_dir);
    assert(session.Run(entry,cpu,0x1000)==0);
    assert(ran==1);
    assert(mem.Read32(0x0A000404)==1);
    const std::string metadata=fake_title+"/TitleMeta.xbx";
    fd=open(metadata.c_str(),O_RDONLY);assert(fd>=0);
    uint32_t value=0;assert(read(fd,&value,4)==4&&value==0x12345678);
    close(fd);assert(unlink(metadata.c_str())==0);
    const std::string image=fake_title+"/TitleImage.xbx";
    fd=open(image.c_str(),O_RDONLY);assert(fd>=0);
    assert(read(fd,&value,4)==4&&value==0x76543210);
    close(fd);assert(unlink(image.c_str())==0);
    const std::string save_image=fake_title+"/SaveImage.xbx";
    fd=open(save_image.c_str(),O_RDONLY);assert(fd>=0);
    assert(read(fd,&value,4)==4&&value==0x13579bdf);
    close(fd);assert(unlink(save_image.c_str())==0);
    // Direct negative controls on the exact writable path.
    XbeDiscFiles files(mem,dir,partition_dir);
    const char name[]="\\Device\\Harddisk0\\partition1\\UDATA\\56550039\\TitleMeta.xbx";
    mem.Write(0x10900,name,sizeof(name));
    mem.Write32(0x10940,(uint32_t(sizeof(name))<<16)|uint32_t(sizeof(name)-1));
    mem.Write32(0x10944,0x10900);mem.Write32(0x10950,0);mem.Write32(0x10954,0x10940);
    assert(symlink(path.c_str(),metadata.c_str())==0);
    assert(files.Open(0x10960,0x40100000,0x10950,0x10968,3,0x22)==0xc0000022u);
    assert(unlink(metadata.c_str())==0);
    assert(link(path.c_str(),metadata.c_str())==0);
    assert(files.Open(0x10960,0x40100000,0x10950,0x10968,3,0x22)==0xc0000022u);
    assert(unlink(metadata.c_str())==0);
    {
        // Title save tree (RP6 50a22bf: saving did not work). Paths go through
        // the U: link XAPI creates; dispositions follow NtCreateFile.
        const char u_name[]="U:";const char u_target[]="\\Device\\Harddisk0\\Partition1\\UDATA\\56550039";
        mem.Write(0x11200,u_name,sizeof(u_name));mem.Write(0x11210,u_target,sizeof(u_target));
        mem.Write32(0x11280,(uint32_t(sizeof(u_name))<<16)|uint32_t(sizeof(u_name)-1));mem.Write32(0x11284,0x11200);
        mem.Write32(0x11288,(uint32_t(sizeof(u_target))<<16)|uint32_t(sizeof(u_target)-1));mem.Write32(0x1128c,0x11210);
        assert(files.CreateLink(0x11280,0x11288)==0);
        auto guest_open=[&](const std::string& p,uint32_t access,uint32_t disposition,uint32_t options){
            mem.Write(0x11000,p.data(),p.size());
            mem.Write32(0x11100,(uint32_t(p.size()+1)<<16)|uint32_t(p.size()));mem.Write32(0x11104,0x11000);
            mem.Write32(0x11110,0);mem.Write32(0x11114,0x11100);
            return files.Open(0x11120,access,0x11110,0x11128,disposition,options);
        };
        auto info=[&]{return mem.Read32(0x1112c);};
        auto handle=[&]{return mem.Read32(0x11120);};
        const std::string save_dir=fake_title+"/5A0F0001";
        // Create the save directory; a second CREATE collides.
        assert(guest_open("U:\\5A0F0001",0x00100001,2,0x21)==0&&info()==2);
        struct stat st{};assert(stat(save_dir.c_str(),&st)==0&&S_ISDIR(st.st_mode)&&(st.st_mode&0777)==0700);
        auto dir_handle=handle();
        assert(guest_open("U:\\5A0F0001",0x00100001,2,0x21)==0xc0000035u);
        // Create, write and read back a file; set its size.
        assert(guest_open("U:\\5A0F0001\\SaveMeta.xbx",0xc0100000,5,0x60)==0&&info()==2);
        auto file=handle();
        mem.Write(0x11300,"HULKSAVE",8);
        assert(files.WriteMetadata(file,0x11128,0x11300,8,0)==0&&mem.Read32(0x1112c)==8);
        int64_t zero=0;mem.Write(0x11310,&zero,8);
        assert(files.Read(file,0x11128,0x11320,8,0x11310)==0&&std::memcmp(mem.Base()+0x11320,"HULKSAVE",8)==0);
        int64_t four=4;mem.Write(0x11330,&four,8);
        assert(files.Set(file,0x11128,0x11330,8,20)==0);
        assert(stat((save_dir+"/SaveMeta.xbx").c_str(),&st)==0&&st.st_size==4&&(st.st_mode&0777)==0600);
        assert(files.Close(file));
        // OVERWRITE_IF on an existing file truncates and reports overwritten.
        assert(guest_open("U:\\5A0F0001\\savemeta.xbx",0xc0100000,5,0x60)==0&&info()==3);
        file=handle();
        assert(stat((save_dir+"/SaveMeta.xbx").c_str(),&st)==0&&st.st_size==0);
        // Save entries are writable FATX entries, not READONLY like the disc
        // (RP6 acaf843: the first save was created, the second never written).
        auto set_name=[&](const std::string& p){
            mem.Write(0x11000,p.data(),p.size());
            mem.Write32(0x11100,(uint32_t(p.size()+1)<<16)|uint32_t(p.size()));
        };
        set_name("U:\\5A0F0001\\SaveMeta.xbx");
        assert(files.FullAttributes(0x11110,0x11400)==0&&mem.Read32(0x11400+48)==0x80);
        set_name("U:\\5A0F0001");
        assert(files.FullAttributes(0x11110,0x11400)==0&&mem.Read32(0x11400+48)==0x10);
        assert(files.Query(file,0x11128,0x11400,40,4)==0&&mem.Read32(0x11400+32)==0x80);
        assert(files.Query(dir_handle,0x11128,0x11400,40,4)==0&&mem.Read32(0x11400+32)==0x10);
        assert(files.Query(file,0x11128,0x11400,56,34)==0&&mem.Read32(0x11400+48)==0x80);
        assert(files.QueryDirectory(dir_handle,0x11128,0x11500,256,1,0,true)==0);
        assert(mem.Read32(0x11500+56)==0x80&&std::memcmp(mem.Base()+0x11500+64,"SaveMeta.xbx",12)==0);
        // The second save: reopen the existing file read/write (FILE_OPEN),
        // write at offset 0 and read the new bytes back.
        assert(files.Close(file));
        assert(guest_open("U:\\5A0F0001\\SaveMeta.xbx",0xc0100080,1,0x60)==0&&info()==1);
        file=handle();
        mem.Write(0x11300,"SECOND",6);mem.Write(0x11310,&zero,8);
        assert(files.WriteMetadata(file,0x11128,0x11300,6,0x11310)==0&&mem.Read32(0x1112c)==6);
        assert(files.Read(file,0x11128,0x11320,6,0x11310)==0&&std::memcmp(mem.Base()+0x11320,"SECOND",6)==0);
        assert(stat((save_dir+"/SaveMeta.xbx").c_str(),&st)==0&&st.st_size==6);
        // Host check of the title's save format: a 3072-byte save.dat with
        // its size in the first 4 bytes and an HMAC-SHA1 trailer under the
        // signature key passes; a damaged trailer or header is reported.
        {
            const uint8_t sig_key[16]={1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
            mem.Write(0x11600,sig_key,16);files.SetSignatureKey(0x11600);
            std::vector<uint8_t> blob(3072,0x5a);
            blob[0]=0x00;blob[1]=0x0c;blob[2]=0;blob[3]=0; // 3072 little-endian
            crypto::Hmac(sig_key,16,blob.data(),3052,nullptr,0,blob.data()+3052);
            auto put=[&](const std::vector<uint8_t>& b){
                int fd=open((save_dir+"/save.dat").c_str(),O_WRONLY|O_CREAT|O_TRUNC,0600);
                assert(fd>=0&&write(fd,b.data(),b.size())==ssize_t(b.size()));close(fd);
            };
            put(blob);
            assert(guest_open("U:\\5A0F0001\\save.dat",0xc0100080,1,0x60)==0&&files.Close(handle()));
            assert(files.LastSaveCheck().find("header_ok=1 blocks=1 sig_ok=1/1")!=std::string::npos);
            blob[3071]^=1;put(blob);
            assert(guest_open("U:\\5A0F0001\\save.dat",0xc0100080,1,0x60)==0&&files.Close(handle()));
            assert(files.LastSaveCheck().find("header_ok=1 blocks=1 sig_ok=0/1")!=std::string::npos);
            blob[3071]^=1;blob[0]=0;blob[1]=0;put(blob);
            assert(guest_open("U:\\5A0F0001\\save.dat",0xc0100080,1,0x60)==0&&files.Close(handle()));
            assert(files.LastSaveCheck().find("header=0 header_ok=0")!=std::string::npos);
            assert(unlink((save_dir+"/save.dat").c_str())==0);
        }
        // A non-empty directory cannot be deleted; the file can.
        uint8_t yes=1;mem.Write(0x11340,&yes,1);
        assert(files.Set(dir_handle,0x11128,0x11340,1,13)==0xc0000101u);
        assert(files.Set(file,0x11128,0x11340,1,13)==0&&files.Close(file));
        assert(stat((save_dir+"/SaveMeta.xbx").c_str(),&st)!=0);
        assert(files.Set(dir_handle,0x11128,0x11340,1,13)==0&&files.Close(dir_handle));
        assert(stat(save_dir.c_str(),&st)!=0);
        // Escapes and limits: "..", depth 3, a directory below a save, a
        // planted symlink and OPEN of a missing file never write the host.
        assert(guest_open("U:\\..\\Escape",0xc0100000,2,0x60)!=0);
        assert(stat((udata+"/Escape").c_str(),&st)!=0);
        assert(guest_open("U:\\5A0F0002",0x00100001,2,0x21)==0);assert(files.Close(handle()));
        assert(guest_open("U:\\5A0F0002\\Sub\\File",0xc0100000,2,0x60)!=0);
        assert(guest_open("U:\\5A0F0002\\Sub",0x00100001,2,0x21)==0xc0000022u);
        assert(symlink(path.c_str(),(fake_title+"/5A0F0002/evil").c_str())==0);
        assert(guest_open("U:\\5A0F0002\\evil",0xc0100000,5,0x60)==0xc0000022u);
        int check=open(path.c_str(),O_RDONLY);char head[4]={};assert(check>=0&&read(check,head,4)==4&&std::memcmp(head,"Hulk",4)==0);close(check);
        assert(guest_open("U:\\5A0F0002\\Missing",0xc0100000,1,0x60)==0xc0000034u);
        assert(unlink((fake_title+"/5A0F0002/evil").c_str())==0&&rmdir((fake_title+"/5A0F0002").c_str())==0);
        // XDeleteSaveGame (XAPI 0x003563F0/0x00212188): open the save folder
        // for delete, then open each entry relative to that handle, clear its
        // attributes, mark it deleted and close it; then delete the folder.
        // Relative opens were denied (RP6 29dfd83: overwriting never worked).
        {
            assert(guest_open("U:\\5A0F0003",0x00100001,2,0x21)==0);assert(files.Close(handle()));
            assert(guest_open("U:\\5A0F0003\\save.dat",0xc0100000,2,0x60)==0);assert(files.Close(handle()));
            assert(guest_open("U:\\5A0F0003\\",0x00110101,1,0x4021)==0);
            const auto folder=handle();
            auto open_in=[&](uint32_t root,const std::string& n,uint32_t access,uint32_t options){
                mem.Write(0x11000,n.data(),n.size());
                mem.Write32(0x11100,(uint32_t(n.size()+1)<<16)|uint32_t(n.size()));mem.Write32(0x11104,0x11000);
                mem.Write32(0x11110,root);mem.Write32(0x11114,0x11100);
                return files.Open(0x11120,access,0x11110,0x11128,1,options);
            };
            assert(open_in(folder,"save.dat",0x00110100,0x4060)==0&&info()==1);
            const auto entry=handle();
            std::array<uint8_t,40> basic{};mem.Write(0x11350,basic.data(),basic.size());
            assert(files.Set(entry,0x11128,0x11350,40,4)==0);
            uint8_t del=1;mem.Write(0x11340,&del,1);
            assert(files.Set(entry,0x11128,0x11340,1,13)==0&&files.Close(entry));
            assert(stat((fake_title+"/5A0F0003/save.dat").c_str(),&st)!=0);
            // Escapes stay rejected relative to the folder too.
            assert(open_in(folder,"..",0x00110100,0x4060)!=0);
            assert(open_in(folder,"a\\b",0x00110100,0x4060)!=0);
            assert(files.Set(folder,0x11128,0x11350,40,4)==0);
            assert(files.Set(folder,0x11128,0x11340,1,13)==0&&files.Close(folder));
            assert(stat((fake_title+"/5A0F0003").c_str(),&st)!=0);
        }
        assert(files.DeleteLink(0x11280)==0);
    }
    assert(rmdir(fake_title.c_str())==0&&symlink(dir,fake_title.c_str())==0);
    assert(files.Open(0x10960,0x40100000,0x10950,0x10968,3,0x22)==0xc0000034u);
    assert(unlink(fake_title.c_str())==0&&rmdir(udata.c_str())==0&&rmdir(title_dir.c_str())==0&&rmdir(tdata.c_str())==0);
    assert(unlink(path.c_str())==0&&unlink(manifest_path.c_str())==0&&unlink(symlink_path.c_str())==0&&rmdir(dir)==0&&rmdir(partition_dir)==0);
}
