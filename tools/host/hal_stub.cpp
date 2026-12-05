// Host stub for main/hal.h: no sensors. Used by tools/sim and
// tools/host/chat_test, which drive main.cpp without hardware.
#include "hal.h"
#include <stdarg.h>
#include <stdio.h>

static bool trace_ = false;
void    hal_begin() {}
HalCaps hal_caps() { return HalCaps{false, false, false}; }
void    hal_poll(uint32_t now_ms, pet::EventDetector& d, bool) { d.tick(now_ms); }
void    hal_set_trace(bool on) { trace_ = on; }
HalStats hal_stats() { return HalStats{0, 0, 0, 0, 0, 0, 0}; }
bool    hal_trace() { return trace_; }
void    hal_trace_line(const char* fmt, ...) {
  if (!trace_) return;
  va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); putchar('\n');
}

// The pack is read from the repo (the host tools run from the repo root); if
// it isn't there the firmware uses its minimal fallback, as on the device.
const char* hal_pack_json(size_t* len) {
  static char buf[12 * 1024];
  static size_t n = 0;
  if (!n) {
    if (FILE* f = fopen("packs/newborn/pack.json", "rb")) {
      n = fread(buf, 1, sizeof buf, f);
      fclose(f);
    }
  }
  *len = n;
  return buf;
}
