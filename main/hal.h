// The only hardware code: hal_m5.cpp on the device, tools/host/hal_stub.cpp
// on the host. Interpreting samples is pet::EventDetector's job.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "pet/events.h"

struct HalCaps {
  bool imu;       // ADV only
  bool mic;
  bool battery;
};

void    hal_begin();   // after M5.begin()
HalCaps hal_caps();

// Call every loop; rate-limits itself. No mic while generating.
void    hal_poll(uint32_t now_ms, pet::EventDetector& d, bool generating);

// For /hal: microseconds per read, raw range of the last mic block.
struct HalStats {
  float imu_us, poll_us, batt_us;
  int   mic_min, mic_max, mic_mean;
  uint32_t mic_blocks;
};
HalStats hal_stats();

const char* hal_pack_json(size_t* len);

// Serial CSV for tools/host/events_test/capture.py:
//   I,t,ax,ay,az,gx,gy,gz  M,t,db  B,t,pct,charging  K,t  T,t  E,t,name,arg
void    hal_set_trace(bool on);
bool    hal_trace();
void    hal_trace_line(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
