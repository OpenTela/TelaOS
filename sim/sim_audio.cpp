#include "sim_audio.h"

#ifdef TELA_SIM_AUDIO
#include "audio/pcm_recorder.h"
#include "hal/audio_output.h"
#include "sim_heap.h"
#include "sim_host_path.h"
#include "sim_stack.h"
#include <SDL.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdlib>

namespace SimAudio {
namespace {
namespace fs = std::filesystem;
constexpr unsigned Frames = Audio::BlockFrames;
fs::path recordings;
bool enabled = false;

// Keep the Lua-visible name short and independent of the user's host directory.
using Filename = std::array<char, 13>;
std::FILE* newFile(Filename& name) {
    if (recordings.empty()) {
        std::fprintf(stderr, "[audio] recording needs a profile or robot output directory\n");
        return nullptr;
    }
    std::error_code ec;
    fs::create_directories(recordings, ec);
    if (ec || !fs::is_directory(fs::symlink_status(recordings, ec)))
        return nullptr;
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
        const unsigned id = (static_cast<unsigned>(now) + attempt) & 0x0FFFFFFF;
        std::snprintf(name.data(), name.size(), "G%07X.WAV", id);
        const auto path = recordings / name.data();
        auto* file = Sim::createExclusive(path);
        if (!file && errno == EEXIST)
            continue;
        if (file)
            std::printf("[audio] recording %s\n", Sim::pathUtf8(path).c_str());
        return file;
    }
    return nullptr;
}

class SdlOutput final : public Audio::Output {
public:
    bool speaker() const override { return true; }
    bool healthy() const override { return true; }
    bool recording() const override { return recorder_.active(); }
    std::string_view filename() const override { return name_.data(); }

    bool open(Audio::Source& source) override {
        if (device_)
            return false;
        SimStack::onHost([this, &source] {
            SimHeap::Host host;
            SDL_AudioSpec desired{};
            desired.freq = Audio::Rate;
            desired.format = AUDIO_S16SYS;
            desired.channels = 1;
            desired.samples = Frames;
            desired.userdata = this;
            desired.callback = render;
            device_ = SDL_OpenAudioDevice(nullptr, 0, &desired, nullptr, 0);
            if (!device_) {
                std::fprintf(stderr, "[audio] cannot open device: %s\n", SDL_GetError());
                return;
            }
            source_ = &source;
            SDL_PauseAudioDevice(device_, 0);
        });
        return device_ != 0;
    }

    bool record(bool begin) override {
        if (begin && (!device_ || recording()))
            return false;
        bool ok = false;
        SimStack::onHost([this, begin, &ok] {
            SimHeap::Host host;
            if (!begin) {
                ok = finishRecording();
                return;
            }
            if (worker_)
                finishRecording();
            if (!recorder_.begin([this] { return newFile(name_); }))
                return;
            worker_ = SDL_CreateThread(writeAudio, "tela-wav", this);
            if (!worker_) {
                recorder_.stop();
                while (recorder_.service())
                    SDL_Delay(1);
                recorder_.release();
                return;
            }
            ok = true;
        });
        return ok;
    }

    void close() override {
        if (!device_)
            return;
        SimStack::onHost([this] {
            SimHeap::Host host;
            SDL_CloseAudioDevice(device_);
            device_ = 0;
            source_ = nullptr;
            finishRecording();
            name_.fill(0);
        });
    }

private:
    static int SDLCALL writeAudio(void* context) {
        auto& self = *static_cast<SdlOutput*>(context);
        while (self.recorder_.service())
            SDL_Delay(15);
        return 0;
    }

    bool finishRecording() {
        if (!worker_)
            return false;
        recorder_.stop();
        SDL_WaitThread(worker_, nullptr);
        worker_ = nullptr;
        const bool ok = recorder_.release();
        if (!ok)
            std::fprintf(stderr, "[audio] incomplete recording: %s\n", name_.data());
        return ok;
    }

    static void SDLCALL render(void* context, Uint8* bytes, int length) {
        auto& self = *static_cast<SdlOutput*>(context);
        auto* pcm = reinterpret_cast<int16_t*>(bytes);
        unsigned remaining = static_cast<unsigned>(length) / sizeof(int16_t);
        while (remaining) {
            const unsigned count = std::min(Frames, remaining);
            self.source_->render(pcm, count);
            self.recorder_.submit(pcm, count);
            pcm += count;
            remaining -= count;
        }
    }

    SDL_AudioDeviceID device_ = 0;
    Audio::Source* source_ = nullptr;
    Audio::Recorder recorder_;
    SDL_Thread* worker_ = nullptr;
    Filename name_{};
};

SdlOutput speaker;
}

bool enable(const fs::path& directory) {
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        std::fprintf(stderr, "[audio] SDL initialization failed: %s\n", SDL_GetError());
        return false;
    }
    enabled = true;
    if (!directory.empty())
        recordings = directory / "Recordings";
    return true;
}

Audio::Output* output() { return enabled ? &speaker : nullptr; }

void shutdown() {
    if (!enabled)
        return;
    speaker.close();
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    enabled = false;
}
}  // namespace SimAudio
#endif
