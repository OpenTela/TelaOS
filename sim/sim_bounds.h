#pragma once

#include <iosfwd>
#include "sim_panel.h"

namespace Sim {
// Extra fields for the robot's opt-in bounds dump. Never used in firmware.
void dumpBounds(std::ostream& out, lv_obj_t* object, Panel& panel);
}
