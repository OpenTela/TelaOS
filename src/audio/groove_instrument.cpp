#include "audio/groove_instrument.h"
#include <algorithm>
#include <cstdlib>

namespace Groove {
bool Instrument::start() {
    if (engine_)
        return device_.healthy();
    engine_ = P::create<Engine>();
    if (!engine_)
        return false;
    engine_->reset();
    if (device_.open(*this))
        return true;
    engine_.reset();
    return false;
}

bool Instrument::apply(const Program& program) {
    if (!program.valid())
        return false;
    const bool stop = !program.play && !program.trigger;
    if (!engine_ && stop)
        return true;
    if (!start())
        return false;
    {
        std::lock_guard<std::mutex> guard(lock_);
        // The last parameter snapshot wins. Hits have their own bounded queue.
        // STOP cannot be crowded out, and invalidates earlier queued hits.
        if (stop) {
            pendingHits_ = 0;
            stop_ = true;
        }
        if (program.trigger) {
            if (pendingHits_ == hits_.size())
                return false;
            hits_[pendingHits_++] = {program.trigger, program.key};
        }
        latest_ = program;
        latest_.trigger = 0;
        pending_ = true;
    }
    const bool sequence = tone_ && program.play && program.panel;
    if (sequence != sequence_) {
        sequence_ = sequence;
        if (sequence)
            tone_->beginSequence();
        else
            tone_->set(0);
    }
    return true;
}

void Instrument::receive() {
    std::unique_lock<std::mutex> guard(lock_, std::try_to_lock);
    if (!guard || !pending_)
        return;
    if (stop_ && latest_.play) {
        // A restart arrived before the next audio block. Reset the transport first.
        auto stopped = latest_;
        stopped.play = false;
        engine_->apply(stopped);
    }
    engine_->apply(latest_);
    renderTone_ = tone_ && latest_.panel && latest_.play;
    for (unsigned i = 0; i < pendingHits_; ++i) {
        latest_.trigger = hits_[i].track;
        latest_.key = hits_[i].key;
        engine_->apply(latest_);
    }
    pendingHits_ = 0;
    stop_ = pending_ = false;
}

void Instrument::render(int16_t* samples, unsigned frames) {
    receive();
    unsigned peak = peak_.load() * 24 / 25;
    for (unsigned i = 0; i < frames; ++i) {
        samples[i] = engine_->next();
        const unsigned amplitude = std::abs(static_cast<int>(samples[i]));
        peak = std::max(peak, amplitude);
    }
    if (renderTone_)
        tone_->retune(engine_->panelHz());
    peak_.store(std::min(24000u, peak));
    position_.store(engine_->step());
}

int Instrument::position() const {
    return device_.healthy() ? position_.load() : -1;
}

unsigned Instrument::tone(unsigned hz) {
    sequence_ = false;
    return tone_ ? tone_->set(hz) : 0;
}

bool Instrument::record(bool begin) {
    if (begin && !start())
        return false;
    return device_.record(begin);
}

void Instrument::close() {
    tone(0);
    device_.close();
    engine_.reset();
    position_.store(0);
    peak_.store(0);
    renderTone_ = pending_ = stop_ = false;
    pendingHits_ = 0;
}
} // namespace Groove
