#pragma once

#include <cstdint>

namespace UI {

// Only consulted after all real faces have missed. Never guess a letter
// from another script or try to reconstruct a lost input byte.
struct GlyphAlternative {
    uint32_t symbol = 0;
    const char* icon = nullptr;
};

inline GlyphAlternative glyphAlternative(uint32_t cp) {
    if (cp >= 0xff01 && cp <= 0xff5e)
        return {cp - 0xfee0};
    switch (cp) {
        case 0xfffd: return {'?'};
        case U'‐': case U'‑': case U'‒': case U'–': case U'—': case U'−': return {'-'};
        case U'‘': case U'’': case U'′': case U'ʼ': return {'\''};
        case U'“': case U'”': case U'„': case U'″': return {'"'};
        case U'‹': return {'<'};
        case U'›': return {'>'};
        case U'⁄': case U'∕': return {'/'};
        case U'∗': return {'*'};
        case U'∙': case U'•': case U'‧': case U'⋅': return {U'·'};
        case U'❖': case U'◆': case U'♦': return {U'•'};
        case U'✕': case U'✖': return {U'×', "close"};
        case U'✔': case U'✅': return {U'✓', "check"};
        case U'❌': case U'✗': case U'✘': return {'x', "close"};
        case U'↩': return {0, "keyboard_return"};
        case U'⟵': case U'⬅': return {U'←', "arrow_back"};
        case U'⟶': case U'➡': case U'➜': case U'➔': return {U'→', "arrow_forward"};
        case U'⬆': return {U'↑', "arrow_upward"};
        case U'⬇': return {U'↓', "arrow_downward"};
        case U'▸': case U'▷': return {'>', "play_arrow"};
        case U'▾': case U'▼': return {0, "expand_more"};
        case U'▴': case U'▲': return {0, "expand_less"};
        case U'☰': case U'≡': return {0, "menu"};
        case U'…': case U'⋯': return {0, "more_horiz"};
        case U'⋮': return {0, "more_vert"};
        case U'⌂': case U'🏠': return {0, "home"};
        case U'🔎': case U'🔍': return {0, "search"};
        case U'💾': return {0, "save"};
        case U'📁': case U'📂': return {0, "folder"};
        case U'📄': return {0, "description"};
        case U'📅': return {0, "calendar_month"};
        case U'📷': return {0, "photo_camera"};
        case U'🖼': return {0, "image"};
        case U'🗑': return {0, "delete"};
        case U'🔒': return {0, "lock"};
        case U'🔓': return {0, "lock_open"};
        case U'🔔': return {0, "notifications"};
        case U'✏': case U'🖊': return {0, "edit"};
        case U'💬': return {0, "chat"};
        case U'📧': return {0, "mail"};
        case U'📞': return {0, "call"};
        case U'🌐': return {0, "language"};
        case U'❤': case U'💙': return {U'♥', "favorite"};
        case U'⭐': return {U'★', "star"};
        case U'🔥': return {0, "local_fire_department"};
        case U'🔋': return {0, "battery_full"};
        case U'🔊': return {0, "volume_up"};
        case U'🔇': return {0, "volume_off"};
        case U'❓': return {'?', "help"};
        case U'❗': return {'!', "error"};
        default: return {};
    }
}

}  // namespace UI
