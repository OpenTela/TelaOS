#pragma once

#include <SDL.h>
#include <string>

namespace Sim {

void drawHostText(SDL_Renderer* renderer, const std::string& value, int x, int baseline, int right, SDL_Color color);

}  // namespace Sim
