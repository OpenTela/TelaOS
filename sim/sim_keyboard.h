#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace Sim {

enum class EditKey {
    Text, Left, Right, Up, Down, Home, End, Backspace, Delete,
    Enter, Cancel, Tab, SelectAll, Copy, Cut, Paste, Shortcut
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
void connectClipboard();
bool hasKeyButtons();
bool hasShortcut(std::string_view key);
bool hasDefaultInput();
void dismissInactiveKeyboards();
void applyKeyboardInput(const EditInput& input);

}  // namespace Sim
