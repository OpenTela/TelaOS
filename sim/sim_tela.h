// sim_tela.h — simulator services for the TelaOS firmware build.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>

namespace SimTela {

void initializeClock(bool automated);
uint32_t now();                                         // virtual ms since power-on
void setDelayHook(std::function<void(uint32_t ms)> h);  // runs inside every delay()
void setFontSmoothing(bool enabled);
void setDesktopFontScale(int percent);
int flashData(const std::filesystem::path& data_dir);   // data/ → LittleFS, like `pio uploadfs`
uint64_t sleptMs();                                     // virtual ms the board light-slept

}  // namespace SimTela
