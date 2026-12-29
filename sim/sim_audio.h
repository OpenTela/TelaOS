#pragma once

#include <filesystem>

// CI can point this simulator at a firmware checkout predating Audio.
#if __has_include("hal/audio_output.h") && __has_include("audio/pcm_recorder.h")
#define TELA_SIM_AUDIO 1
namespace Audio { class Output; }

namespace SimAudio {
bool enable(const std::filesystem::path& directory);
Audio::Output* output();
void shutdown();
}
#endif
