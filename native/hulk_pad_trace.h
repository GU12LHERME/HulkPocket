#pragma once
#include "hulk_pad_script.h"
#include <fstream>
#include <string>
#include <utility>

namespace hulkpocket {
// HPAD1, then 19 bytes per guest frame: connected flag and the Xbox state.
class HulkPadTrace {
public:
    using Sample = std::pair<bool, HulkPadScript::State>;
    enum class Mode { Off, Record, Replay };
    static constexpr unsigned limit = 10800;
    bool Recording() const { return mode_ == Mode::Record; }

    void Configure(Mode mode, const std::string& path, unsigned frames) {
        mode_ = mode;
        count_ = frames;
        samples_.clear();
        if (mode == Mode::Off) return;
        if (!frames || frames > limit) throw std::invalid_argument("Invalid pad trace frame limit");
        samples_.reserve(frames);
        if (mode == Mode::Record) return;
        std::ifstream in(path, std::ios::binary);
        char magic[5]{};
        if (!in.read(magic, 5) || std::string_view(magic, 5) != "HPAD1")
            throw std::invalid_argument("Invalid pad trace header");
        for (unsigned i = 0; i < frames; ++i) {
            int connected = in.get();
            HulkPadScript::State state{};
            if ((connected != 0 && connected != 1) ||
                !in.read(reinterpret_cast<char*>(state.data()), state.size()))
                throw std::invalid_argument("Truncated or invalid pad trace");
            samples_.emplace_back(connected != 0, state);
        }
        if (in.peek() != EOF) throw std::invalid_argument("Pad trace exceeds frame limit");
    }

    Sample At(unsigned frame, const Sample& live) {
        if (mode_ == Mode::Off) return live;
        if (frame >= count_) return {};
        if (mode_ == Mode::Record && frame >= samples_.size())
            samples_.resize(frame + 1, live);
        return samples_[frame];
    }

    void Save(const std::string& path) const {
        if (mode_ != Mode::Record || samples_.empty()) return;
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write("HPAD1", 5);
        for (const auto& [connected, state] : samples_) {
            out.put(connected ? 1 : 0);
            out.write(reinterpret_cast<const char*>(state.data()), state.size());
        }
        out.close();
        if (!out) throw std::runtime_error("Could not write pad trace");
    }

private:
    Mode mode_ = Mode::Off;
    unsigned count_ = 0;
    std::vector<Sample> samples_;
};
}
