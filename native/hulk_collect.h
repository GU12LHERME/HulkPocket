#pragma once
// Opt-in collect mode (HULK_COLLECT_FAILURES=1, launcher "Coletar erros").
// Default runs stop at the first unsupported draw or NV2A method, so each
// device run finds one gap. In collect mode such a draw is skipped and such
// a method is dropped from its packet, each distinct reason is printed once
// with its full dump, and a summary lists every reason with its count and
// first frame. Images in a collect run are not trustworthy by design: the
// report says so up front. It never changes default (strict) runs, and it
// never covers memory-safety or kernel failures, which still stop.
#include <cstdint>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
namespace hulkpocket {
class CollectLog {
public:
    enum class Result {Off,First,Repeat};
    static constexpr size_t kMaxReasons=256;
    void Enable(bool on){std::lock_guard g(lock_);enabled_=on;counts_.clear();total_=0;}
    bool Enabled()const{return enabled_;}
    void SetFrame(unsigned frame){frame_=frame;}
    // Count one skipped draw or method. Reasons beyond kMaxReasons share one
    // overflow bucket so a pathological run cannot grow the report unbounded.
    Result Record(const char* kind,const std::string& reason){
        if(!enabled_)return Result::Off;
        std::lock_guard g(lock_);
        std::string key=std::string(kind)+": "+reason;
        if(counts_.size()>=kMaxReasons&&!counts_.count(key))key=std::string(kind)+": (further distinct reasons)";
        auto [it,inserted]=counts_.try_emplace(key,Entry{0,frame_});
        ++it->second.count;++total_;
        if(inserted)std::fprintf(stderr,"HULK COLLECT FIRST frame=%u %s\n",frame_,key.c_str());
        return inserted?Result::First:Result::Repeat;
    }
    void Summary()const{
        if(!enabled_)return;
        std::lock_guard g(lock_);
        std::fprintf(stderr,"HULK COLLECT SUMMARY distinct=%zu skipped=%llu (images in this run are not trustworthy)\n",
            counts_.size(),static_cast<unsigned long long>(total_));
        for(const auto& [key,e]:counts_)
            std::fprintf(stderr,"HULK COLLECT REASON count=%llu first_frame=%u %s\n",
                static_cast<unsigned long long>(e.count),e.first_frame,key.c_str());
    }
    uint64_t Total()const{return total_;}
    size_t Distinct()const{return counts_.size();}
private:
    struct Entry{uint64_t count;unsigned first_frame;};
    mutable std::mutex lock_;
    bool enabled_=false;
    unsigned frame_=0;
    uint64_t total_=0;
    std::map<std::string,Entry> counts_;
};
inline CollectLog collect_log;
}
