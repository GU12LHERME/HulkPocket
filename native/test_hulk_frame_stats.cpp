#include "hulk_frame_stats.h"
#include <cassert>
#include <cmath>
int main(){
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
}
