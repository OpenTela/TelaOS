#pragma once

// Keep the simulator filesystem shim in sync with its backend, even when
// TELAOS_DIR selects an older firmware checkout.
#include "../../ci/stubs/LittleFS.h"
