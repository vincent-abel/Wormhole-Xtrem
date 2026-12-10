// printf-style formatting into a std::string, for the short texts of the HUD and the notices.
#pragma once

#include <cstdarg>
#include <cstdio>
#include <string>

namespace wx {

#if defined(__GNUC__)
__attribute__((format(printf, 1, 2)))
#endif
inline std::string fmt(const char* format, ...) {
    char buf[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buf, sizeof buf, format, args);
    va_end(args);
    return buf;
}

}  // namespace wx
