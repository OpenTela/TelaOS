#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace SimPreview {

bool open(const std::filesystem::path& path, std::string& error);
bool isPath(std::string_view path);

}  // namespace SimPreview
