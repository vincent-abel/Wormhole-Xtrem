// A folder for a test program's files under the system's temporary folder, named after the test and
// the process: tests run side by side (ctest -j, or two checkouts tested at once) never share one, so
// one never empties another's while it is in use.
#pragma once
#include <filesystem>
#include <string>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#include "core/paths.h"

namespace wx {

inline std::filesystem::path testDirectory(const std::string& name) {
#ifdef _WIN32
    const long process = long(_getpid());
#else
    const long process = long(getpid());
#endif
    return std::filesystem::temp_directory_path() / fsPath(name + "-" + std::to_string(process));
}

}  // namespace wx
