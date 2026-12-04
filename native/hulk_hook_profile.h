#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <time.h>
namespace hulkpocket {
// Optional sampled hook profiler. CPU and wall times are inclusive across
// nested callbacks; not an estimate of recompiled instruction hotspots.
class HulkHookProfile {
    struct Stat {uint32_t ordinal=0;uint64_t samples=0,cpu_ns=0,wall_ns=0;};
    std::array<Stat,512> stats_{};
    std::mutex mutex_;
    uint64_t dropped_=0;
    bool printed_=false;
    static uint64_t CpuNs(){
        timespec t{};if(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t)!=0)return 0;
        return uint64_t(t.tv_sec)*1000000000ull+uint64_t(t.tv_nsec);
    }
    void Add(uint32_t ordinal,uint64_t cpu,uint64_t wall){
        std::lock_guard<std::mutex> guard(mutex_);
        size_t i=(uint64_t(ordinal)*2654435761u)%stats_.size();
        for(size_t n=0;n<stats_.size();++n,i=(i+1)%stats_.size()){
            auto& s=stats_[i];
            if(!s.samples||s.ordinal==ordinal){
                s.ordinal=ordinal;++s.samples;s.cpu_ns+=cpu;s.wall_ns+=wall;return;
            }
        }
        ++dropped_;
    }
public:
    const bool enabled;
    explicit HulkHookProfile(bool on=[](){const char* value=std::getenv("HULK_GUEST_PROFILE");return value&&std::strcmp(value,"1")==0;}()):enabled(on){}
    uint64_t Samples(){std::lock_guard<std::mutex> guard(mutex_);uint64_t total=0;for(const auto& s:stats_)total+=s.samples;return total;}
    struct Scope {
        HulkHookProfile* owner=nullptr;
        uint32_t ordinal=0;uint64_t cpu=0;
        std::chrono::steady_clock::time_point start{};
        Scope(HulkHookProfile& profile,uint32_t op,uint32_t thread):ordinal(op){
            if(!profile.enabled)return;
            thread_local uint32_t rng=(0x9e3779b9u^thread)|1u;
            rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;
            if(rng&31u)return;
            owner=&profile;start=std::chrono::steady_clock::now();cpu=CpuNs();
        }
        ~Scope(){
            if(!owner)return;
            const auto end=CpuNs();
            const auto wall=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count();
            owner->Add(ordinal,cpu&&end>=cpu?end-cpu:0,wall>0?uint64_t(wall):0);
        }
        Scope(const Scope&)=delete;
        Scope& operator=(const Scope&)=delete;
    };
    void Print(){
        if(!enabled)return;
        std::lock_guard<std::mutex> guard(mutex_);
        if(printed_)return;
        printed_=true;
        auto sorted=stats_;
        std::sort(sorted.begin(),sorted.end(),[](const Stat& a,const Stat& b){return a.cpu_ns>b.cpu_ns;});
        uint64_t samples=0;for(const auto& s:sorted)samples+=s.samples;
        std::fprintf(stderr,"HULK GUEST PROFILE samples=%llu dropped=%llu rate=1/32 inclusive=1\n",(unsigned long long)samples,(unsigned long long)dropped_);
        for(size_t i=0;i<16&&sorted[i].samples;++i){
            const auto& s=sorted[i];
            std::fprintf(stderr,"HULK GUEST PROFILE ordinal=%08X samples=%llu cpu_ms=%.3f wall_ms=%.3f\n",s.ordinal,(unsigned long long)s.samples,s.cpu_ns/1000000.0,s.wall_ns/1000000.0);
        }
    }
};
}
