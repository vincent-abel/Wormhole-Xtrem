// A trace of the time each frame takes, and of the parts of the frame that took most of it, for finding
// the frames that stutter. Off unless a file is given (`--frame-log FILE` or $WORMHOLE_FRAME_LOG): then
// each frame writes one line, "frame wall_ms work_ms  part=ms part=ms ...", the parts above a tenth of a
// millisecond, the longest first.
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/paths.h"

namespace wx::trace {

class FrameTrace {
public:
    using Clock = std::chrono::steady_clock;

    static FrameTrace& get() {
        static FrameTrace instance;
        return instance;
    }
    bool open(const std::string& path) {
        if (file_) std::fclose(file_);
        file_ = openFile(path, "w");
        if (file_) std::fputs("# frame wall_ms work_ms parts...\n", file_);
        last_ = Clock::now();
        return file_ != nullptr;
    }
    ~FrameTrace() {
        if (file_) std::fclose(file_);
    }
    bool on() const { return file_ != nullptr; }

    // Called once a frame, as it starts.
    void beginFrame() {
        if (!file_) return;
        begin_ = Clock::now();
        parts_.clear();
    }
    // Called once a frame, once its picture is finished (the GPU waited for, so that what the frame
    // asked of it counts in the frame).
    void endFrame(uint64_t frame) {
        if (!file_) return;
        const Clock::time_point now = Clock::now();
        const double wall = ms(now - last_), work = ms(now - begin_);
        last_ = now;
        std::sort(parts_.begin(), parts_.end(), [](const Part& a, const Part& b) { return a.ms > b.ms; });
        std::fprintf(file_, "%llu %.2f %.2f", static_cast<unsigned long long>(frame), wall, work);
        for (const Part& p : parts_)
            if (p.ms >= 0.1) std::fprintf(file_, " %s=%.1f", p.name, p.ms);
        std::fputc('\n', file_);
        std::fflush(file_);
    }
    // Time spent outside a frame (waiting for loads in a recording) is not counted in the next one.
    void skip() { last_ = Clock::now(); }

    void add(const char* name, double milliseconds) {
        for (Part& p : parts_)
            if (p.name == name || std::strcmp(p.name, name) == 0) {
                p.ms += milliseconds;
                return;
            }
        parts_.push_back({name, milliseconds});
    }

    static double ms(Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); }

private:
    struct Part {
        const char* name;
        double ms;
    };
    FrameTrace() = default;
    std::FILE* file_ = nullptr;
    Clock::time_point begin_{}, last_{};
    std::vector<Part> parts_;
};

// Times the enclosing block into the frame's part `name` (a string literal).
class Scope {
public:
    explicit Scope(const char* name) : name_(FrameTrace::get().on() ? name : nullptr) {
        if (name_) start_ = FrameTrace::Clock::now();
    }
    ~Scope() {
        if (name_) FrameTrace::get().add(name_, FrameTrace::ms(FrameTrace::Clock::now() - start_));
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    const char* name_;
    FrameTrace::Clock::time_point start_{};
};

}  // namespace wx::trace

#define WX_TRACE_CAT2(a, b) a##b
#define WX_TRACE_CAT(a, b) WX_TRACE_CAT2(a, b)
#define WX_TRACE(name) ::wx::trace::Scope WX_TRACE_CAT(wxTraceScope_, __LINE__)(name)
