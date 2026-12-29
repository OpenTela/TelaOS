#pragma once
#include <cstdint>
#ifdef TELAOS_SIM
#include <lvgl.h>
#endif

namespace UI::ClipboardMenu {
enum class Action { SelectAll, Copy, Cut, Paste, Close };

void init();
bool active();
void openAt(int32_t x, int32_t y);
void perform(Action action);
#ifdef TELAOS_SIM
lv_obj_t* control(Action action);
#endif
} // namespace UI::ClipboardMenu
