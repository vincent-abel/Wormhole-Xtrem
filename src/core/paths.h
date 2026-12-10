// Paths in the game are UTF-8 strings everywhere: the files given on the command line or found in the
// environment, the assets, the settings and the saves, the cache. On Windows the narrow functions of the
// C library, the std::string constructors of the streams and of std::filesystem::path, getenv and the
// argv of main all speak the local code page instead, which turns a user named "José" or an install
// folder with an accent into another path: every file the game opens goes through these helpers, which
// use the wide functions there. Elsewhere they are the plain functions.
#pragma once
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace wx {

// The path named by a UTF-8 string, for std::filesystem and for the constructors of the file streams
// (std::ifstream in(fsPath(name)) opens it through the wide functions on Windows).
std::filesystem::path fsPath(const std::string& utf8);
// A path as a UTF-8 string (path.string() is in the local code page on Windows).
std::string utf8Path(const std::filesystem::path& path);
// An environment variable, in UTF-8; empty when unset.
std::string environment(const char* name);
// Sets an environment variable to a UTF-8 value (for tests and tools). False if it could not.
bool setEnvironment(const char* name, const std::string& value);
// std::fopen for a UTF-8 path.
std::FILE* openFile(const std::string& path, const char* mode);
// Reads a whole file into `out`. False when it cannot be opened or read, or holds more than `maxBytes`;
// `error` then says why.
bool readWholeFile(const std::string& path, std::vector<uint8_t>& out, std::string& error, size_t maxBytes = size_t(1) << 30);
// The program's arguments in UTF-8, argv[0] first. On Windows they are read again from the wide command
// line, since argv holds them in the local code page; elsewhere they are argv as it is.
std::vector<std::string> utf8Arguments(int argc, char** argv);

}  // namespace wx
