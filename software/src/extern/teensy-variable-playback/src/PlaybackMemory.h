#pragma once

#include "OC_core.h"
#include <new>

extern "C" uint8_t external_psram_size;

namespace newdigate {

// Preserve Phazerville's RAM2 headroom for other applets.
inline bool playbackRAM2Available(size_t bytes) {
    const int free_ram = OC::CORE::FreeRam();
    return free_ram > OC::CORE::RAM2_HEADROOM &&
           bytes <= size_t(free_ram - OC::CORE::RAM2_HEADROOM);
}

} // namespace newdigate
