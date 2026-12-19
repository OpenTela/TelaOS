#pragma once

#include <filesystem>

namespace SimStorage {

// Apply user changes after flashing the packaged files. Holds the profile lock until exit.
bool mount(const std::filesystem::path& directory);

// Arduino File::close() cannot return an error. The simulator checks this after firmware runs.
bool healthy();
const std::filesystem::path& profileDirectory();

}  // namespace SimStorage
