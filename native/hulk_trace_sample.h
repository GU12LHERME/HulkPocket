#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
namespace hulkpocket {
// HULK_COMPACT_REPORT=1 (the Android preview) keeps the report pipe light.
// Steady-state lines repeated every frame or every save-list poll are
// sampled; failures always print at their call sites. One session at
// acaf843 wrote 1.5 million lines, mostly this repetition, and the save
// opens pushed every other retained event out of the report.
inline bool CompactReportTrace(){
    const char* p=std::getenv("HULK_COMPACT_REPORT");
    return p&&std::strcmp(p,"1")==0;
}
// One wall clock for report lines that must be lined up (save operations,
// audio windows): seconds since the first call in this process.
inline double ReportSeconds(){
    static const auto start=std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
}
// Bytes read from the extracted disc (not the save tree). The audio window
// prints the per-window delta: a stalled streaming thread stops reading
// (RP6 48a20ad: in-game background sound stopped after a save attempt).
inline std::atomic<uint64_t> disc_read_bytes{0};
// Keep startup and periodic frame evidence, plus a requested bounded
// run's final frame. Full diagnostics retain their original cadence.
inline constexpr bool FrameTraceSample(bool compact,bool detailed,uint32_t frame,uint32_t limit){
    return !compact||detailed||frame<=2||frame%60==0||(limit&&frame>=limit);
}
// Without compact mode every occurrence prints. With it: the first 16,
// then every 1024th (DiagnosticTracePoll's cadence).
inline bool TraceSample(std::atomic<unsigned>& count){
    const unsigned n=count.fetch_add(1,std::memory_order_relaxed)+1;
    return !CompactReportTrace()||n<=16||n%1024==0;
}
}
