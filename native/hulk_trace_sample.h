#pragma once
#include <atomic>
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
// Without compact mode every occurrence prints. With it: the first 16,
// then every 1024th (DiagnosticTracePoll's cadence).
inline bool TraceSample(std::atomic<unsigned>& count){
    const unsigned n=count.fetch_add(1,std::memory_order_relaxed)+1;
    return !CompactReportTrace()||n<=16||n%1024==0;
}
}
