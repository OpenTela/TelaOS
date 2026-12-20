#pragma once

// The build selects capabilities. The document format selects the engine.
#ifndef TELA_SUPPORT_JS
#define TELA_SUPPORT_JS 0
#endif

namespace ScriptFeatures {
constexpr bool javascript = TELA_SUPPORT_JS != 0;
constexpr unsigned loopStack = javascript ? 32 * 1024 : 16 * 1024;
constexpr unsigned jsStack = 16 * 1024;
constexpr unsigned jsHeap = 1024 * 1024;
}  // namespace ScriptFeatures
