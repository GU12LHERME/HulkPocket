#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
namespace hulkpocket {
// Split only at token boundaries. Reserve ample space for the record prefix
// and interval/part labels within the Android collector's 4096-byte limit.
inline std::vector<std::string> HulkPerfCounterChunks(std::string_view counters){
    constexpr size_t limit=3000;
    std::vector<std::string> chunks;
    std::string current;
    while(!counters.empty()){
        const auto start=counters.find_first_not_of(' ');
        if(start==std::string_view::npos)break;
        counters.remove_prefix(start);
        auto end=counters.find(' ');
        if(end==std::string_view::npos)end=counters.size();
        auto token=counters.substr(0,end);
        counters.remove_prefix(end);
        if(token.size()>limit)token="perf_oversize_token=1";
        if(!current.empty()&&current.size()+1+token.size()>limit){
            chunks.push_back(std::move(current));current.clear();
        }
        if(!current.empty())current+=' ';
        current.append(token);
    }
    if(!current.empty())chunks.push_back(std::move(current));
    return chunks;
}
// Per-window cumulative hooks are differenced per frame. Replay is part of
// draw; residual is intentionally not labeled as recompiled guest CPU time.
// compiles/pipelines/decodes are renderer work counts (shader compiles,
// pipeline creations, texture decodes) that explain cold-start spikes.
struct HulkFrameBreakdown {
    uint64_t draw=0,replay=0,wait=0,vblank=0,readback=0,window=0,post=0,draws=0;
    uint64_t compiles=0,pipelines=0,decodes=0;
    HulkFrameBreakdown Since(const HulkFrameBreakdown& p)const{
        return {draw-p.draw,replay-p.replay,wait-p.wait,vblank-p.vblank,
                readback-p.readback,window-p.window,post-p.post,draws-p.draws,
                compiles-p.compiles,pipelines-p.pipelines,decodes-p.decodes};
    }
    uint64_t ExclusiveHookUs()const{return draw+wait+vblank+readback+window+post;}
};
struct HulkSlowFrameWindow {
    uint64_t frame=0,max_us=0,over50=0,over67=0,over50_compile=0;
    HulkFrameBreakdown previous{},worst{};
    void Add(uint64_t index,uint64_t interval,const HulkFrameBreakdown& cumulative){
        const auto delta=cumulative.Since(previous);previous=cumulative;
        if(!interval)return; // first present has no preceding interval
        if(interval>50000){++over50;if(delta.compiles||delta.pipelines)++over50_compile;}
        if(interval>66667)++over67;
        if(interval>max_us){frame=index;max_us=interval;worst=delta;}
    }
    uint64_t ResidualUs()const{
        const auto hooks=worst.ExclusiveHookUs();return max_us>hooks?max_us-hooks:0;
    }
};

// Bounded cumulative histogram: 0.5 ms bins up to 2 s, plus overflow.
// Percentiles return bucket upper edges (-1 for overflow). Slowest-one-
// percent FPS uses the mean of a partially selected boundary bucket.
struct HulkFrameStats {
    static constexpr size_t bins=4001;
    static constexpr uint64_t bin_us=500;
    std::array<uint64_t,bins> counts{},sums{};
    uint64_t frames=0,total_us=0;
    void Add(uint64_t us){
        const size_t i=std::min<uint64_t>(us/bin_us,bins-1);
        ++counts[i];sums[i]+=us;++frames;total_us+=us;
    }
    double MeanMs()const{return frames?double(total_us)/frames/1000.0:0;}
    double Fps()const{return total_us?double(frames)*1000000.0/total_us:0;}
    double PercentileMs(unsigned percent)const{
        if(!frames||!percent||percent>100)return -1;
        uint64_t rank=(frames*percent+99)/100;
        for(size_t i=0;i<bins;++i){
            if(rank<=counts[i])return i==bins-1?-1:double((i+1)*bin_us)/1000.0;
            rank-=counts[i];
        }
        return -1;
    }
    double Low1Fps()const{
        if(!frames)return 0;
        const uint64_t n=(frames+99)/100;
        uint64_t left=n;double us=0;
        for(size_t i=bins;i--&&left;){
            if(!counts[i])continue;
            const auto take=std::min(left,counts[i]);
            us+=double(sums[i])*double(take)/double(counts[i]);left-=take;
        }
        return us?double(n)*1000000.0/us:0;
    }
};
}
