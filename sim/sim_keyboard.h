#pragma once

#include <optional>
#include <string>

namespace Sim {

enum class EditKey {
    Text, Left, Right, Up, Down, Home, End, Backspace, Delete,
    Enter, Cancel, Tab, SelectAll, Copy, Cut
};

struct EditInput {
    EditKey key = EditKey::Text;
    bool shift = false;
    bool word = false;
    std::string text;
};

struct InputBounds {
    const void* field;
    int x;
    int y;
    int width;
    int height;
    bool operator==(const InputBounds&) const = default;
};

// Coordinates in the firmware panel. Apply edits on the firmware stack.
std::optional<InputBounds> keyboardInputBounds();
bool hasKeyButtons();
bool hasDefaultInput();
void dismissInactiveKeyboards();
void applyKeyboardInput(const EditInput& input);

}  // namespace Sim
