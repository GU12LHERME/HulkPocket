#include "hulk_frame_stats.h"
#include <cassert>
#include <cmath>
#include "hulk_hook_profile.h"
#include "hulk_trace_sample.h"
#include "vulkan_experiment/descriptor_batch_cache.h"
int main(){
    std::string counters;
    for(unsigned i=0;i<500;++i)counters+=" vk_test_"+std::to_string(i)+"="+std::to_string(i);
    const auto chunks=hulkpocket::HulkPerfCounterChunks(counters);
    assert(chunks.size()>1);
    std::string rebuilt;
    for(const auto& chunk:chunks){assert(!chunk.empty()&&chunk.size()<=3000);rebuilt+=" "+chunk;}
    assert(rebuilt==counters);
    assert(hulkpocket::HulkPerfCounterChunks("   ").empty());
    assert(hulkpocket::HulkPerfCounterChunks(std::string(3001,'x'))[0]=="perf_oversize_token=1");
    unsigned traced=0;
    for(unsigned frame=1;frame<=4560;++frame){
        traced+=hulkpocket::FrameTraceSample(true,false,frame,0);
        assert(hulkpocket::FrameTraceSample(false,false,frame,0));
        assert(hulkpocket::FrameTraceSample(true,true,frame,0));
    }
    assert(traced==78);
    assert(hulkpocket::FrameTraceSample(true,false,17,17));
    assert(!hulkpocket::FrameTraceSample(true,false,17,0));
    hulkpocket::HulkFrameStats s;
    assert(s.PercentileMs(95)==-1&&s.Low1Fps()==0);
    for(int i=0;i<98;++i)s.Add(30000);
    s.Add(60000);s.Add(100000);
    assert(s.frames==100&&s.total_us==3100000);
    assert(s.PercentileMs(95)==30.5&&s.PercentileMs(99)==60.5);
    assert(std::abs(s.Low1Fps()-10)<0.0001);
    s.Add(3000000);
    assert(s.PercentileMs(100)==-1);
    assert(s.Low1Fps()>0);
    hulkpocket::HulkSlowFrameWindow w;
    w.Add(0,0,{100,50,0,0,10,20,0,1});
    w.Add(1,30000,{10100,5050,0,0,1010,1020,0,11});
    w.Add(2,70000,{30100,15050,2000,0,3010,4020,1000,31});
    assert(w.frame==2&&w.max_us==70000&&w.over50==1&&w.over67==1);
    assert(w.worst.draw==20000&&w.worst.replay==10000&&w.worst.draws==20&&w.ResidualUs()==42000);
    w={};w.Add(3,33000,{1000,500,0,0,0,0,0,1});
    assert(w.frame==3&&w.worst.draw==1000&&w.ResidualUs()==32000);
    // Work attribution: only slow frames that compiled or created pipelines count.
    w={};w.Add(0,0,{0,0,0,0,0,0,0,0,2,1,5});
    w.Add(1,60000,{40000,30000,0,0,0,0,0,9,5,4,9});
    w.Add(2,55000,{70000,50000,0,0,0,0,0,18,5,4,12});
    w.Add(3,33000,{80000,55000,0,0,0,0,0,27,6,4,12});
    assert(w.over50==2&&w.over50_compile==1&&w.frame==1);
    assert(w.worst.compiles==3&&w.worst.pipelines==3&&w.worst.decodes==4);
    hulkpocket::HulkHookProfile disabled(false),enabled(true);
    for(unsigned i=0;i<4096;++i){
        hulkpocket::HulkHookProfile::Scope off(disabled,1,1);
        hulkpocket::HulkHookProfile::Scope on(enabled,i%4,1);
    }
    assert(disabled.Samples()==0&&enabled.Samples()>0&&enabled.Samples()<4096);
    hulkpocket::vkexp::DescriptorBatchCache<256> cache;
    for(unsigned i=0;i<256;++i){
        auto [slot,inserted]=cache.FindOrInsert({i,1,2,3,4,5,6,7},i);
        assert(slot==i&&inserted);
    }
    for(unsigned i=0;i<256;++i){
        auto [slot,inserted]=cache.FindOrInsert({i,1,2,3,4,5,6,7},0);
        assert(slot==i&&!inserted);
    }
    cache.clear();assert(cache.empty());
    auto [slot,inserted]=cache.FindOrInsert({255,1,2,3,4,5,6,7},0);
    assert(slot==0&&inserted);
}
