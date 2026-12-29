#pragma once

#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Sim {

std::vector<std::string> commandLine(int argc, char** argv);
std::filesystem::path userProfilePath();
bool openHostDirectory(const std::filesystem::path& directory);
std::FILE* createExclusive(const std::filesystem::path& path);

inline std::filesystem::path hostPath(std::string_view text) {
    return std::filesystem::path{std::u8string(text.begin(), text.end())};
}

inline std::string pathUtf8(const std::filesystem::path& path) {
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

}  // namespace Sim
