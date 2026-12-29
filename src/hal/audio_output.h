#pragma once

#include <cstdint>
#include <string_view>

namespace Audio {
// Native mono signed PCM. The endpoint supplies the sample clock.
inline constexpr unsigned Rate = 24000;
inline constexpr unsigned BlockFrames = 128;

class Source {
public:
    // Called on the audio thread. No allocation, waiting or file I/O.
    virtual void render(int16_t* samples, unsigned frames) = 0;
protected:
    virtual ~Source() = default;
};

// Optional single-frequency transducer. Only the owner may acquire or release it.
class Tone {
public:
    virtual unsigned set(unsigned hz) = 0;
    virtual unsigned frequency() const = 0;
    virtual void beginSequence() = 0;
    virtual void retune(unsigned hz) = 0;
protected:
    virtual ~Tone() = default;
};

class Output {
public:
    // The source must outlive close(). close() joins callbacks and finalizes recording.
    virtual bool open(Source& source) = 0;
    virtual void close() = 0;
    virtual bool healthy() const = 0;
    virtual bool speaker() const = 0;
    virtual Tone* tone() { return nullptr; }
    virtual bool record(bool begin) = 0;
    virtual bool recording() const = 0;
    virtual std::string_view filename() const = 0;
protected:
    virtual ~Output() = default;
};
} // namespace Audio
