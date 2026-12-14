#include "core/thread_priority.h"

#if defined(__linux__)
#include <sys/resource.h>
#include <unistd.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace wx {

LowThreadPriority::LowThreadPriority() {
#if defined(__linux__)
    before_ = getpriority(PRIO_PROCESS, id_t(gettid()));
    setpriority(PRIO_PROCESS, id_t(gettid()), 19);
#elif defined(_WIN32)
    before_ = GetThreadPriority(GetCurrentThread());
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
#endif
}

LowThreadPriority::~LowThreadPriority() {
#if defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), before_);
#endif
}

}  // namespace wx
