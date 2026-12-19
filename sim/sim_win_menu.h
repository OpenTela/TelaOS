#pragma once

#include "sim_window.h"

namespace Sim {

void nativeMenuAttach(SDL_Window* window, Window& owner);
void nativeMenuDetach(SDL_Window* window);
void nativeMenuVisible(SDL_Window* window, bool visible);
void nativeMenuRefresh(SDL_Window* window, bool desktop, int scale, int colorBits, int effectiveColorBits,
                       bool smoothing, std::optional<bool> embeddedIcons, bool fullscreen,
                       const std::vector<std::filesystem::path>& recent);
std::filesystem::path nativeChooseFile(SDL_Window* window, bool save);
int nativeWindowScale(SDL_Window* window);

}  // namespace Sim
