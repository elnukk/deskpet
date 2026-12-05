// hal.h on M5Unified (Cardputer ADV; the original is untested).
#include "hal.h"
#include <M5Unified.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <esp_timer.h>
#include <driver/gpio.h>

// Embedded by main/CMakeLists.txt (with a trailing NUL).
extern const char default_pack_start[] asm("_binary_pack_json_start");
extern const char default_pack_end[]   asm("_binary_pack_json_end");

const char* hal_pack_json(size_t* len) {
  *len = (size_t)(default_pack_end - default_pack_start);
  return default_pack_start;
}

static HalCaps  caps_ = {false, false, false};
static bool     trace_ = false;
static uint32_t last_imu_ = 0, last_batt_ = 0;
static bool     batt_once_ = false;

// 20 ms blocks at 16 kHz: two queued in M5Unified's slots, one measured.
static constexpr uint32_t MIC_RATE = 16000;
static constexpr int      MIC_N    = 320;
static int16_t mic_buf_[3][MIC_N];
static int     mic_q_[2];            // buffer indices, oldest first
static int     mic_qn_ = 0, mic_next_ = 0;

static float imu_us_ = 0, poll_us_ = 0, batt_us_ = 0;
static int   mic_min_ = 0, mic_max_ = 0, mic_mean_ = 0;
static uint32_t mic_blocks_ = 0;
static inline void avg(float& a, int64_t v) { a += ((float)v - a) / 32.0f; }

HalStats hal_stats() {
  return HalStats{imu_us_, poll_us_, batt_us_, mic_min_, mic_max_, mic_mean_, mic_blocks_};
}

void hal_set_trace(bool on) { trace_ = on; }
bool hal_trace() { return trace_; }

void hal_trace_line(const char* fmt, ...) {
  if (!trace_) return;
  va_list ap;
  va_start(ap, fmt);
  vprintf(fmt, ap);
  va_end(ap);
  putchar('\n');
}

void hal_begin() {
  caps_.imu = M5.Imu.isEnabled();
  // M5GFX 0.2.x display probing leaves GPIO46 (mic data) as an output, so the
  // mic reads a constant. Fixed in M5Unified 0.3.1 (#456); drop after upgrading.
  auto board = M5.getBoard();
  if (board == m5::board_t::board_M5Cardputer || board == m5::board_t::board_M5CardputerADV) {
    gpio_reset_pin(GPIO_NUM_46);
    gpio_set_direction(GPIO_NUM_46, GPIO_MODE_INPUT);
    gpio_set_pull_mode(GPIO_NUM_46, GPIO_PULLDOWN_ONLY);
  }
  if (M5.Mic.isEnabled()) {
    auto cfg = M5.Mic.config();
    cfg.sample_rate = MIC_RATE;
    M5.Mic.config(cfg);
    caps_.mic = M5.Mic.begin();
  }
  caps_.battery = M5.Power.getBatteryLevel() >= 0;
}

HalCaps hal_caps() { return caps_; }

static float blockDb(const int16_t* s, int n) {
  double acc = 0;
  int mn = 32767, mx = -32768;
  long sum = 0;
  for (int i = 0; i < n; i++) {
    if (s[i] < mn) mn = s[i];
    if (s[i] > mx) mx = s[i];
    sum += s[i];
  }
  mic_min_ = mn; mic_max_ = mx; mic_mean_ = (int)(sum / n);
  mic_blocks_++;
  for (int i = 0; i < n; i++) acc += (double)s[i] * s[i];
  double rms = sqrt(acc / n);
  return rms < 1.0 ? -96.0f : (float)(20.0 * log10(rms / 32768.0));
}

void hal_poll(uint32_t now, pet::EventDetector& d, bool generating) {
  int64_t t_poll = esp_timer_get_time();
  if (caps_.imu && now - last_imu_ >= 20) {
    last_imu_ = now;
    int64_t t0 = esp_timer_get_time();
    bool fresh = M5.Imu.update();
    avg(imu_us_, esp_timer_get_time() - t0);
    if (fresh) {
      auto data = M5.Imu.getImuData();
      d.imu(now, data.accel.x, data.accel.y, data.accel.z,
            data.gyro.x, data.gyro.y, data.gyro.z);
      hal_trace_line("I,%lu,%.3f,%.3f,%.3f,%.1f,%.1f,%.1f", (unsigned long)now,
                     data.accel.x, data.accel.y, data.accel.z,
                     data.gyro.x, data.gyro.y, data.gyro.z);
    }
  }

  if (caps_.mic) {
    int busy = (int)M5.Mic.isRecording();
    while (mic_qn_ > busy) {
      float db = blockDb(mic_buf_[mic_q_[0]], MIC_N);
      d.micLevel(now, db);
      hal_trace_line("M,%lu,%.1f", (unsigned long)now, db);
      mic_q_[0] = mic_q_[1];
      mic_qn_--;
    }
    // record() blocks when its slot is busy: at most two queued.
    while (!generating && mic_qn_ < 2) {
      if (!M5.Mic.record(mic_buf_[mic_next_], MIC_N, MIC_RATE)) break;
      mic_q_[mic_qn_++] = mic_next_;
      mic_next_ = (mic_next_ + 1) % 3;
    }
  }

  if (caps_.battery && (!batt_once_ || now - last_batt_ >= 5000)) {
    batt_once_ = true;
    last_batt_ = now;
    int64_t t0 = esp_timer_get_time();
    int pct = M5.Power.getBatteryLevel();
    bool chg = M5.Power.isCharging() == m5::Power_Class::is_charging;
    avg(batt_us_, esp_timer_get_time() - t0);
    d.battery(now, pct, chg);
    hal_trace_line("B,%lu,%d,%d", (unsigned long)now, pct, (int)chg);
  }

  d.tick(now);
  avg(poll_us_, esp_timer_get_time() - t_poll);
}
