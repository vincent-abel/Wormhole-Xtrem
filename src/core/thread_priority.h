// Background work that must not hold up the frames or the terrain: the thread that runs it asks the
// system to give it only the time the others leave.
#pragma once

namespace wx {

// Lowers the priority of the calling thread to the least while it lives. On Linux a thread has a nice
// value of its own, which it cannot raise again: the thread is to end with the work (std::async makes a
// thread for each task there). Elsewhere a thread may be taken from a pool, and gets its priority back.
class LowThreadPriority {
public:
    LowThreadPriority();
    ~LowThreadPriority();
    LowThreadPriority(const LowThreadPriority&) = delete;
    LowThreadPriority& operator=(const LowThreadPriority&) = delete;

private:
    int before_ = 0;
};

}  // namespace wx
