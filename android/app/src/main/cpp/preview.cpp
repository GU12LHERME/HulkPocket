#include <jni.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <unistd.h>
#include <fcntl.h>
#include <algorithm>
#include <deque>
#include <fstream>
#include <thread>
#include <chrono>
#include <atomic>
#include <string>
#include <vector>
#define main HulkPreviewMain
#include "hulk_xbe_local_diagnostic.cpp"
#undef main
namespace {
std::atomic<bool> running{false};
std::string Str(JNIEnv* e,jstring s){
    if(!s)return {};
    const char* p=e->GetStringUTFChars(s,nullptr);
    if(!p)return {};
    std::string r(p);e->ReleaseStringUTFChars(s,p);return r;
}
class Report {
    int saved_=-1,saved_out_=-1;
    std::thread drain_;
public:
    explicit Report(const std::string& path){
        int p[2];if(pipe(p))throw std::runtime_error("Preview report pipe failed");
        saved_=dup(STDERR_FILENO);saved_out_=dup(STDOUT_FILENO);
        if(saved_<0||saved_out_<0||dup2(p[1],STDERR_FILENO)<0||dup2(p[1],STDOUT_FILENO)<0){
            if(saved_>=0){dup2(saved_,STDERR_FILENO);close(saved_);}
            if(saved_out_>=0){dup2(saved_out_,STDOUT_FILENO);close(saved_out_);}
            close(p[0]);close(p[1]);throw std::runtime_error("Preview report redirect failed");
        }
        close(p[1]);
        drain_=std::thread([fd=p[0],path]{
            std::deque<std::string> tail,events,input_events,collect_events,perf_events,audio_events,save_events,save_key_events,crypto_first;
            std::string last_swap,last_checksum,last_perf;
            std::string line;char buffer[8192];uint64_t n=0;
            auto last=std::chrono::steady_clock::now();
            auto flush=[&]{
                std::ofstream out(path+".tmp",std::ios::trunc);if(!out)return;
                out<<"HulkPocket preview report lines="<<n<<"\n";
                out<<"Retained input events:\n";
                for(const auto& l:input_events)out<<l<<'\n';
                if(!perf_events.empty()){
                    // Every 60-frame window, so slow scenes stay visible after the run.
                    out<<"Retained performance windows:\n";
                    for(const auto& l:perf_events)out<<l<<'\n';
                }
                if(!audio_events.empty()){
                    // Ten-second mixer windows: shows when and how sound stopped.
                    out<<"Retained audio windows:\n";
                    for(const auto& l:audio_events)out<<l<<'\n';
                }
                if(!save_key_events.empty()||!crypto_first.empty()){
                    // Writes, creations, deletions and format checks from the
                    // start of the session, never evicted by menu polling,
                    // then the first signature computations (RP6 3a44e14: the
                    // save's creation fell out of the newest-1500 window).
                    out<<"Retained save writes and checks:\n";
                    for(const auto& l:save_key_events)out<<l<<'\n';
                    out<<"First save signature computations:\n";
                    for(const auto& l:crypto_first)out<<l<<'\n';
                }
                if(!save_events.empty()){
                    // Every title save tree operation, newest kept.
                    out<<"Retained save events:\n";
                    for(const auto& l:save_events)out<<l<<'\n';
                }
                if(!collect_events.empty()){
                    out<<"Retained collect-mode events:\n";
                    for(const auto& l:collect_events)out<<l<<'\n';
                }
                out<<"Retained graphics and error events:\n";
                for(const auto& l:events)out<<l<<'\n';
                out<<last_swap<<'\n'<<last_checksum<<'\n'<<last_perf<<"\nFinal raw context:\n";
                for(const auto& l:tail)out<<l<<'\n';
                out.close();if(out)std::rename((path+".tmp").c_str(),path.c_str());
            };
            for(;;){
                auto count=read(fd,buffer,sizeof(buffer));if(count<0&&errno==EINTR)continue;
                if(count<=0)break;
                for(ssize_t i=0;i<count;++i){
                    if(buffer[i]=='\n'){
                        ++n;
                        if(line.starts_with("HULK COLLECT ")){
                            collect_events.push_back(line);if(collect_events.size()>1024)collect_events.pop_front();
                        }
                        if(line.starts_with("HULK AUDIO WINDOW ")){
                            audio_events.push_back(line);if(audio_events.size()>360)audio_events.pop_front();
                        }
                        if(line.starts_with("XBOX SAVE ")||line.starts_with("XBOX WRITE ")){
                            save_events.push_back(line);if(save_events.size()>1500)save_events.pop_front();
                            const bool key=line.starts_with("XBOX WRITE ")||line.find(" WRITE PASS ")!=std::string::npos||
                                line.starts_with("XBOX SAVE CHECK ")||line.find(" info=2 ")!=std::string::npos||
                                line.find(" info=3 ")!=std::string::npos||line.find(" delete=1")!=std::string::npos||
                                line.find(" class=13 ")!=std::string::npos||line.starts_with("XBOX SAVE TRACE ")||
                                line.starts_with("XBOX SAVE OPEN FAIL ");
                            if(key&&save_key_events.size()<2000)save_key_events.push_back(line);
                            if(line.starts_with("XBOX SAVE CRYPTO ")&&crypto_first.size()<300)crypto_first.push_back(line);
                        }
                        if(line.starts_with("HULK INPUT ")){
                            input_events.push_back(line);if(input_events.size()>256)input_events.pop_front();
                        }
                        if(line.starts_with("HULK PAD TRACE ")||line.starts_with("HULK SWAPCHAIN ")||line.starts_with("HULK PIPELINE CACHE ")||line.starts_with("HULK SHADER CACHE ")||line.starts_with("HULK REVISION ")||line.starts_with("HULK GUEST PROFILE ")||line.starts_with("HULK SESSION ")||line.starts_with("HULK VULKAN OPTIONS ")||line.starts_with("HULK RENDERER ")||line.starts_with("HULK OBSERVERS ")||line.starts_with("HULK AUTOMATION ")||line.starts_with("HULK VBLANK ")||line.starts_with("D3D TEXTURE DECODE ")||line.starts_with("Guest stopped:")||
                           line.starts_with("D3D VULKAN DRAW FAILURE")||line.starts_with("D3D LIVE PUSH FAILURE")||
                           line.starts_with("D3D DECLARATION ")||line.starts_with("D3D TWO-SIDED PROGRAM ")||line.starts_with("D3D COPYRECTS ")||line.starts_with("D3D PIXEL SHADER ")||line.starts_with("D3D SAMPLER ")||line.starts_with("D3D FIXED STAGE ")||line.starts_with("HULK DISPLAY ")||line.starts_with("HULK FPS60 ")||
                           line.starts_with("HULK AAUDIO STARTUP ")||line.starts_with("HULK AAUDIO SUMMARY")||line.starts_with("HULK AUDIO SUMMARY")||
                           (line.starts_with("D3D LIGHT ")&&(!line.starts_with("D3D LIGHT OBSERVE")||line.ends_with("accepted=0")))||
                           line.starts_with("HULK CRT MATH ")||
                           line.starts_with("D3D PACKED NORMAL ")||line.starts_with("D3D INVALID POSITION")||line.starts_with("D3D UNTEXTURED DIFFUSE ")||
                           line.starts_with("D3D XYZ ISOLATION")||line.starts_with("D3D TEXTURE CAPTURE")||line.starts_with("D3D ORIGINAL TEXTURED QUAD REPLAY:")||line.starts_with("Guest entry status:")){
                            events.push_back(line);if(events.size()>256)events.pop_front();
                        }
                        if(line.starts_with("D3D ORIGINAL SWAP OFFSCREEN PASS:"))last_swap=line;
                        if(line.starts_with("D3D FRAME CHECKSUM "))last_checksum=line;
                        if(line.starts_with("D3D PERF ")){
                            // One complete primary window plus bounded counter
                            // continuations; retain at least the previous
                            // ~400 windows at today's counter volume.
                            if(!line.starts_with("D3D PERF COUNTERS "))last_perf=line;
                            perf_events.push_back(line);if(perf_events.size()>1600)perf_events.pop_front();
                        }
                        tail.push_back(std::move(line));line.clear();if(tail.size()>4096)tail.pop_front();
                    }
                    else if(line.size()<4096)line+=buffer[i];
                }
                auto now=std::chrono::steady_clock::now();
                if(now-last>std::chrono::seconds(2)){flush();last=now;}
            }
            if(!line.empty()){tail.push_back(line);if(tail.size()>4096)tail.pop_front();}
            flush();close(fd);
        });
    }
    ~Report(){
        std::cout.flush();std::cerr.flush();std::fflush(nullptr);
        dup2(saved_,STDERR_FILENO);dup2(saved_out_,STDOUT_FILENO);
        close(saved_);close(saved_out_);if(drain_.joinable())drain_.join();
    }
};
}
extern "C" JNIEXPORT void JNICALL Java_com_hulkpocket_diagnostic_GameActivity_nativeSurface(JNIEnv* e,jclass,jobject surface){
    ANativeWindow* w=surface?ANativeWindow_fromSurface(e,surface):nullptr;
    hulkpocket::preview_host.Window(w);if(w)ANativeWindow_release(w);
}
extern "C" JNIEXPORT void JNICALL Java_com_hulkpocket_diagnostic_GameActivity_nativeInput(JNIEnv* e,jclass,jboolean connected,jint buttons,jbyteArray analog,jint lx,jint ly,jint rx,jint ry){
    hulkpocket::HulkPadScript::State s{};s[0]=uint8_t(buttons);s[1]=uint8_t(buttons>>8);
    if(analog&&e->GetArrayLength(analog)==8)e->GetByteArrayRegion(analog,0,8,reinterpret_cast<jbyte*>(s.data()+2));
    unsigned i=10;for(int v:{lx,ly,rx,ry}){uint16_t n=uint16_t(std::clamp(v,-32768,32767));s[i++]=uint8_t(n);s[i++]=uint8_t(n>>8);}
    hulkpocket::preview_host.Input(connected,s);
}
extern "C" JNIEXPORT void JNICALL Java_com_hulkpocket_diagnostic_GameActivity_nativeStop(JNIEnv*,jclass){hulkpocket::preview_host.stop.store(true);}
// Automated runs (debug launcher extras): bounded input script and frame limit.
// Empty script / non-positive limit keep the interactive defaults.
static std::string automation_script;static int automation_frames=0;static bool automation_diagnostic=false;static bool vulkan_profile=false,vulkan_legacy=false,guest_profile=false,vulkan_swapchain=false;
static std::string apk_revision,guest_opt,module_sha;
static int pad_mode=0;
static std::string pad_directory;
extern "C" JNIEXPORT void JNICALL Java_com_hulkpocket_diagnostic_GameActivity_nativePadTrace(JNIEnv* e,jclass,jint mode,jstring directory){
    pad_mode=mode;
    pad_directory=directory?Str(e,directory):"";
}
// Opt-in collect mode (launcher checkbox / hulk_collect extra): skip
// unsupported draws and drop rejected NV2A methods, list every reason.
static bool collect_failures=false;
extern "C" JNIEXPORT void JNICALL Java_com_hulkpocket_diagnostic_GameActivity_nativeCollect(JNIEnv*,jclass,jboolean on){
    collect_failures=on;
}
// Display options (launcher checkboxes): the title's native 16:9 mode and
// 60 fps gameplay pacing (hulk_title_display.h).
static bool display_widescreen=false,display_fps60=false;
extern "C" JNIEXPORT void JNICALL Java_com_hulkpocket_diagnostic_GameActivity_nativeDisplay(JNIEnv*,jclass,jboolean widescreen,jboolean fps60){
    display_widescreen=widescreen;display_fps60=fps60;
}
extern "C" JNIEXPORT void JNICALL Java_com_hulkpocket_diagnostic_GameActivity_nativeConfigure(JNIEnv* e,jclass,jstring script,jint frames,jboolean diagnostic,jboolean profile,jboolean legacy,jboolean guest,jstring revision,jstring opt,jstring sha,jboolean swapchain){
    automation_diagnostic=diagnostic;vulkan_profile=profile;vulkan_legacy=legacy;guest_profile=guest;apk_revision=revision?Str(e,revision):std::string();guest_opt=opt?Str(e,opt):"unknown";module_sha=sha?Str(e,sha):"";vulkan_swapchain=swapchain;
    automation_script=script?Str(e,script):std::string();
    automation_frames=frames>0&&frames<=10800?frames:0;
}
extern "C" JNIEXPORT jint JNICALL Java_com_hulkpocket_diagnostic_GameActivity_nativeRun(JNIEnv* e,jclass,jstring disc,jstring module,jstring partition,jstring log,jstring fvf,jboolean vulkan){
    if(running.exchange(true))return 2;
    int result=2;
    try{
        auto d=Str(e,disc),m=Str(e,module),p=Str(e,partition),l=Str(e,log);
        Report report(l);
        std::fprintf(stderr,"HULK REVISION apk=%s guest_opt=%s module_sha256=%s\n",apk_revision.c_str(),guest_opt.c_str(),module_sha.c_str());
        auto f=Str(e,fvf);
        if(f.size()!=8||f.find_first_not_of("0123456789abcdefABCDEF")!=std::string::npos)
            throw std::runtime_error("Invalid FVF in local preview package");
#ifdef HULK_ENABLE_VULKAN_PREVIEW
        setenv("HULK_RENDERER",vulkan?"vulkan":"gles",1);
#else
        if(vulkan)throw std::runtime_error("Vulkan preview not compiled");
        setenv("HULK_RENDERER","gles",1);
#endif
        if(vulkan_profile)setenv("HULK_VULKAN_PROFILE","1",1);else unsetenv("HULK_VULKAN_PROFILE");
        if(vulkan_legacy)setenv("HULK_VULKAN_LEGACY","1",1);else unsetenv("HULK_VULKAN_LEGACY");
        if(guest_profile)setenv("HULK_GUEST_PROFILE","1",1);else unsetenv("HULK_GUEST_PROFILE");
        if(vulkan&&vulkan_swapchain&&!vulkan_legacy)setenv("HULK_VULKAN_SWAPCHAIN","1",1);else unsetenv("HULK_VULKAN_SWAPCHAIN");
        std::fprintf(stderr,"HULK VULKAN OPTIONS profile=%u legacy=%u guest_profile=%u swapchain=%u\n",unsigned(vulkan_profile),unsigned(vulkan_legacy),unsigned(guest_profile),unsigned(vulkan&&vulkan_swapchain&&!vulkan_legacy));
        setenv("HULK_FVF_SHADER",f.c_str(),1);
        setenv("HULK_ISOLATE_INVALID_XYZ","1",1);
        setenv("HULK_CONTINUE_CREATE","1",1);setenv("HULK_CONTINUE_DRAW","1",1);setenv("HULK_CONTINUE_SWAP","1",1);
        const bool continuous=vulkan&&!automation_diagnostic&&!collect_failures&&automation_script.empty()&&!automation_frames;
        if(continuous)setenv("HULK_CONTINUOUS_GAMEPLAY","1",1);else unsetenv("HULK_CONTINUOUS_GAMEPLAY");
        setenv("HULK_FRAME_LIMIT","10800",1);setenv("HULK_WATCHDOG_SECONDS","600",1);setenv("HULK_DRAW_LIMIT",vulkan?"8192":"128",1);
        std::fprintf(stderr,"HULK SESSION mode=%s frame_limit=%u watchdog_seconds=%u\n",continuous?"gameplay":"diagnostic",continuous?0u:unsigned(automation_frames?automation_frames:10800),hulkpocket::SessionWatchdogSeconds());
        setenv("HULK_COMPACT_AUDIO_TRACE","1",1);setenv("HULK_COMPACT_REPORT","1",1);setenv("HULK_AUDIO_OUTPUT","1",1);
        unsetenv("HULK_INPUT_SCRIPT");unsetenv("HULK_AUDIO_PCM");unsetenv("HULK_REPLAY_BITMAP");
        if(display_widescreen)setenv("HULK_WIDESCREEN","1",1);else unsetenv("HULK_WIDESCREEN");
        if(display_fps60)setenv("HULK_FPS60","1",1);else unsetenv("HULK_FPS60");
        std::fprintf(stderr,"HULK DISPLAY widescreen=%u fps60=%u\n",unsigned(display_widescreen),unsigned(display_fps60));
        if(!automation_script.empty())setenv("HULK_INPUT_SCRIPT",automation_script.c_str(),1);
        if(automation_frames)setenv("HULK_FRAME_LIMIT",std::to_string(automation_frames).c_str(),1);
        hulkpocket::collect_log.Enable(collect_failures&&vulkan);
        if(hulkpocket::collect_log.Enabled())
            std::fprintf(stderr,"HULK COLLECT MODE enabled: unsupported draws are skipped and rejected NV2A methods dropped; images are not trustworthy\n");
        std::fprintf(stderr,"HULK AUTOMATION script=%s frame_limit=%s\n",automation_script.empty()?"none":automation_script.c_str(),
            continuous?"unlimited":std::getenv("HULK_FRAME_LIMIT"));
        using PadMode=hulkpocket::HulkPadTrace::Mode;
        const auto mode=pad_mode==1?PadMode::Record:pad_mode==2?PadMode::Replay:PadMode::Off;
        const auto pad_path=pad_directory+"/pad-input.hpad";
        if(mode!=PadMode::Off&&(pad_directory.empty()||!automation_script.empty()||!automation_frames))
            throw std::invalid_argument("Pad trace requires a bounded run without a script");
        hulkpocket::preview_host.trace.Configure(mode,pad_path,automation_frames);
        hulkpocket::preview_host.SampleFrame(0);
        if(mode!=PadMode::Off)
            std::fprintf(stderr,"HULK PAD TRACE mode=%s\n",mode==PadMode::Record?"record":"replay");
        hulkpocket::preview_host.enabled.store(true);
        // Fault lines go straight to this file (the report pipe is lost when
        // the process dies) and the system crash handler then records a
        // tombstone; the launcher's export appends both (RP6 84ba46b).
        const auto slash=l.find_last_of('/');
        const auto private_dir=slash==std::string::npos?std::string("."):l.substr(0,slash);
        if(vulkan&&!vulkan_legacy){
            setenv("HULK_PIPELINE_CACHE",(private_dir+"/vk-pipeline-v1").c_str(),1);
            // Runtime SPIR-V; bound to HULK_SHADER_CACHE_ID (revision + install time, set by GameActivity).
            setenv("HULK_SHADER_CACHE",(private_dir+"/vk-shaders-v1.bin").c_str(),1);
        }else{unsetenv("HULK_PIPELINE_CACHE");unsetenv("HULK_SHADER_CACHE");}
        const std::string note=(slash==std::string::npos?std::string("."):l.substr(0,slash))+"/fault-note.txt";
        hulkpocket::fault_note_fd=open(note.c_str(),O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC,0600);
        hulkpocket::fault_chain_previous=true;
        std::vector<std::string> args={"hulk-preview",d+"/default.xbe",m,"--execute-diagnostic","--disc-root",d,"--partition1-root",p};
        std::vector<char*> argv;for(auto& s:args)argv.push_back(s.data());argv.push_back(nullptr);
        result=HulkPreviewMain(int(args.size()),argv.data());
        hulkpocket::preview_host.trace.Save(pad_path);
    }catch(const std::exception& error){
        if(pad_mode) __android_log_print(ANDROID_LOG_ERROR,"HulkPocket","Pad run failed: %s",error.what());
        result=5;
    }
    if(hulkpocket::fault_note_fd>=0){close(hulkpocket::fault_note_fd);hulkpocket::fault_note_fd=-1;}
    alarm(0);hulkpocket::preview_host.enabled.store(false);running.store(false);return result;
}
