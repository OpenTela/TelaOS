#include "audio/pcm_recorder.h"

namespace Audio {
void Recorder::submit(const int16_t* block, unsigned frames) {
    if (!active())
        return;
    copying_.store(true);
    // Stop can race with the first check. The worker waits for the current
    // producer to leave before closing the WAV or letting the owner free it.
    if (active())
        writer_->submit(block, frames);
    copying_.store(false);
}

bool Recorder::service() {
    if (active() && writer_->drain())
        return true;
    stop();
    if (copying_.load())
        return true;
    saved_ = writer_->finish();
    return false;
}

bool Recorder::release() {
    if (!writer_)
        return false;
    writer_.reset();
    return saved_;
}
} // namespace Audio
