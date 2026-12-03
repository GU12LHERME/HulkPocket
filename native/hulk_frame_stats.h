#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
namespace hulkpocket {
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
