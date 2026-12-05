#include "hulk_pad_trace.h"
#include <cassert>

int main(int argc, char** argv) {
    using Trace = hulkpocket::HulkPadTrace;
    assert(argc == 2);
    const std::string path = argv[1];
    Trace capture;
    Trace::Sample combo{true, {}};
    combo.second[0] = 16;
    combo.second[2] = 255;
    combo.second[9] = 121;
    combo.second[11] = 0x95;
    combo.second[13] = 0x32;
    Trace::Sample idle{true, {}};
    assert(capture.At(20, combo) == combo);
    capture.Configure(Trace::Mode::Record, path, 4);
    assert(capture.At(0, combo) == combo);
    assert(capture.At(0, idle) == combo);
    assert(capture.At(1, combo) == combo);
    assert(capture.At(2, idle) == idle);
    assert(capture.At(3, {}) == Trace::Sample{});
    assert(capture.At(4, combo) == Trace::Sample{});
    capture.Save(path);
    Trace replay;
    replay.Configure(Trace::Mode::Replay, path, 4);
    assert(replay.At(0, idle) == combo);
    assert(replay.At(1, {}) == combo);
    assert(replay.At(2, combo) == idle);
    assert(replay.At(3, combo) == Trace::Sample{});
    try {
        replay.Configure(Trace::Mode::Replay, path, 3);
        assert(false);
    } catch (const std::invalid_argument&) {}
    std::ofstream(path, std::ios::binary | std::ios::app).put(0);
    try {
        replay.Configure(Trace::Mode::Replay, path, 5);
        assert(false);
    } catch (const std::invalid_argument&) {}
    assert(std::remove(path.c_str()) == 0);
}
