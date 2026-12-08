#ifndef OC_CORE_H_
#define OC_CORE_H_

#include <Arduino.h>
#include <stdint.h>
#include "OC_config.h"
#include "OC_strings.h"
#include "OC_ui.h"
#include "OC_menus.h"
#include "util/util_debugpins.h"
#include "src/drivers/display.h"

// workaround for LTO
#undef FLASHMEM
#define FLASHMEM __attribute__((section(".flashmem"), externally_visible))

enum Task : uint16_t {
  PROCESS_IOFRAME,
};

// power-of-two only
static constexpr size_t IO_BUFFER_SIZE = 128;

namespace OC {
  namespace CORE {
    extern volatile uint32_t ticks;
    extern volatile bool app_isr_enabled;
    extern volatile bool display_update_enabled;
    extern volatile bool app_loop_enabled;
    extern size_t queue_max;

    static constexpr int RAM2_HEADROOM = 15360;

    void DeferTask(Task t);
    void FlushTasks();
    int FreeRam();
    void Process(const uint16_t tick);
    size_t get_queue_size();
  }; // namespace CORE

  struct TickCount {
    TickCount() { }
    void Init() {
      last_ticks = 0;
    }

    uint32_t Update() {
      uint32_t now = CORE::ticks;
      uint32_t ticks = now - last_ticks;
      last_ticks = now;
      return ticks;
    }

    void Reset() {
      last_ticks = CORE::ticks;
    }

    uint32_t last_ticks = 0;
  };
}; // namespace OC

template <typename T, size_t max_instances>
struct Factory {
  std::array<T*, max_instances> pool;
  uint16_t mask = 0;

  T* get() {
    for (size_t i = 0; i < max_instances; ++i) {
      if (mask & (1 << i)) continue;

      if (!pool[i]) {
#ifdef __IMXRT1062__
        // use RAM2 first
        void *block = (OC::CORE::FreeRam() > OC::CORE::RAM2_HEADROOM) ? calloc(1, sizeof(T)) : nullptr;
        if (!block) block = extmem_calloc(1, sizeof(T)); // fallback to PSRAM
#else
        void *block = calloc(1, sizeof(T));
#endif
        if (block) pool[i] = new (block) T(); // place new object
        // else cry about it
      }
      if (pool[i]) {
        mask |= (1 << i);
        return pool[i];
      }
    }
    return nullptr;
  }
  void release(T* instance) {
    for (size_t i = 0; i < max_instances; ++i) {
      if (pool[i] == instance) {
        mask &= ~(1 << i);
      }
    }
  }
};

#endif // OC_CORE_H_
