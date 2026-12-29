#pragma once

#include "audio/wav_writer.h"
#include "utils/psram_alloc.h"

namespace Audio {
// One UI owner, one audio producer, one storage worker.
// The owner launches a worker after begin(), requests stop, then joins before release().
class Recorder {
public:
    template<class OpenFile>
    bool begin(OpenFile openFile) {
        if (writer_)
            return false;
        auto pending = P::create<WavWriter>();
        if (!pending || !pending->open(openFile()))
            return false;
        writer_ = std::move(pending);
        saved_ = false;
        accepting_.store(true);
        return true;
    }

    bool active() const { return accepting_.load(); }
    void submit(const int16_t* block, unsigned frames);
    void stop() { accepting_.store(false); }
    // Called at regular intervals on the storage worker. False means it may exit.
    bool service();
    // The owner may also call release() if launching the worker failed.
    bool release();

private:
    P::Ptr<WavWriter> writer_;
    std::atomic<bool> accepting_{false};
    std::atomic<bool> copying_{false};
    bool saved_ = false;
};
} // namespace Audio
