#pragma once

#include "audio/groove_engine.h"

namespace Groove {
// Application-facing sequencer controls. The hardware sees only the rendered PCM.
class Control {
public:
    virtual bool apply(const Program& program) = 0;
    virtual int position() const = 0;     // -1 when output failed, 0 when stopped
    virtual bool record(bool enabled) = 0;
    virtual bool recording() const = 0;
    virtual bool speaker() const { return false; }
    virtual bool supportsTone() const { return false; }
    // Returns the actual timer frequency. Zero releases the tone output.
    virtual unsigned tone(unsigned) { return 0; }
    virtual unsigned panelHz() const { return 0; }
    virtual unsigned energy() const { return 0; }
    virtual std::string_view filename() const { return {}; }
    virtual void close() = 0;
protected:
    virtual ~Control() = default;
};
} // namespace Groove
