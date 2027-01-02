#pragma once

#include <Arduino.h>

namespace newdigate {

// Protect only short state changes. Phazerville's higher-priority control
// ISR can re-enable IRQ_SOFTWARE, so AudioNoInterrupts() alone is not a lock.
// Never perform SD IO, allocation, or other blocking work inside this scope.
class PlaybackCriticalSection {
public:
#if defined(BUILD_FOR_LINUX)
    PlaybackCriticalSection() = default;
    ~PlaybackCriticalSection() = default;
#else
    PlaybackCriticalSection() {
        __asm__ volatile("mrs %0, primask\n\tcpsid i" : "=r"(saved) :: "memory");
    }
    ~PlaybackCriticalSection() {
        __asm__ volatile("msr primask, %0" :: "r"(saved) : "memory");
    }
#endif
    PlaybackCriticalSection(const PlaybackCriticalSection&) = delete;
    PlaybackCriticalSection& operator=(const PlaybackCriticalSection&) = delete;
private:
#if !defined(BUILD_FOR_LINUX)
    uint32_t saved;
#endif
};

} // namespace newdigate
