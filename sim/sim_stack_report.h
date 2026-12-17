#pragma once

#include <cstddef>
#ifdef _WIN32
#include <optional>
#endif

namespace SimStack {

inline constexpr size_t kScenarioCapacity = 512;
inline constexpr char kScenarioPrefix[] = "[sim] scenario: ";
inline constexpr char kOverflowHeader[] =
    "[sim] STACK OVERFLOW: the firmware exceeded its %zu-byte stack (the watch's loop task has %zu)\n";
inline constexpr char kFramesHeader[] = "[sim] stack, deepest first: bytes of each frame, function\n";

#ifdef _WIN32
std::optional<int> monitor();  // exit status in the parent, no value in the debuggee
void registerGuard(const void* guard, size_t span, const void* top, size_t watch, const char* scenario);
#endif

}  // namespace SimStack
