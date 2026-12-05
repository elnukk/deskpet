// Turns timestamped sensor samples (IMU, mic level, battery, keys) into pet
// events.
#pragma once
#include <stdint.h>

namespace pet {

enum class Ev : uint8_t {
  PickedUp,
  PutDown,
  Tilted,
  Shaken,
  Bumped,
  StillFor,       // arg = minutes
  LoudNoise,
  QuietFor,       // arg = minutes
  Clap,
  KeyPressed,
  TypedMessage,
  LowBattery,     // arg = percent
  UserReturned,   // arg = minutes away
  Count
};

const char* evName(Ev e);   // "picked_up"

struct Event {
  Ev       type;
  uint16_t arg;
  uint32_t t_ms;
};

struct EventConfig {
  // Motion: accel in g, gyro in deg/s.
  float gravity_tau_s    = 0.4f;
  float move_gyro_dps    = 25.0f;
  float move_acc_g       = 0.15f;  // gravity removed
  float still_gyro_dps   = 4.0f;
  float still_acc_g      = 0.04f;
  uint32_t settle_ms     = 1500;
  uint32_t pickup_ms     = 250;
  uint32_t putdown_ms    = 1500;
  float tilt_on_deg      = 35.0f;  // from the resting orientation
  float tilt_off_deg     = 20.0f;
  uint32_t tilt_ms       = 500;
  // Shake = time above shake_g on a leaky timer. Real hard shakes never drop
  // low between strokes, so strokes can't be counted (traces/session4).
  float shake_g          = 0.8f;
  uint32_t shake_active_ms = 250;
  uint32_t shake_leak_ms = 600;
  uint32_t shake_cooldown_ms = 2000;
  // A hand on the device: its rattle is not a loud noise.
  float handle_g         = 0.3f;
  float handle_dps       = 90.0f;
  uint32_t handle_mask_ms = 400;
  float bump_g           = 0.6f;
  uint32_t bump_settle_ms = 200;
  uint32_t bump_cooldown_ms = 1000;
  uint16_t still_minutes[2] = {5, 30};

  // Sound: mic block level in dBFS. Tuned on the traces: rooms -75/-66,
  // speech -41..-53, shouts -29..-40, claps -11..-18 with an echo tail.
  float floor_tau_up_s   = 10.0f;
  float floor_tau_down_s = 1.0f;
  float floor_min_db     = -90.0f;
  float active_db        = 15.0f;  // above floor
  // Loud needs an absolute level too: relative-only flagged talk in quiet rooms.
  float loud_abs_db      = -38.0f;
  float loud_db          = 20.0f;
  uint32_t loud_ms       = 80;
  uint32_t loud_dip_ms   = 60;
  uint32_t loud_cooldown_ms = 2000;
  // Clap: an isolated burst with a sharp core, quiet before and after.
  float clap_db          = 35.0f;
  uint32_t clap_max_ms   = 60;
  float clap_core_db     = 20.0f;
  uint32_t clap_max_total_ms = 400;
  uint32_t clap_pre_quiet_ms  = 250;
  uint32_t clap_post_quiet_ms = 200;
  uint32_t clap_cooldown_ms = 300;
  uint32_t key_mask_ms   = 300;    // sound near a key press is the keyboard
  float sound_db         = 8.0f;
  uint16_t quiet_minutes[2] = {5, 30};
  uint32_t unmute_grace_ms = 300;

  // Keys, presence, battery.
  uint32_t key_cooldown_ms = 3000;
  uint32_t return_after_min = 10;
  int low_batt_on_pct    = 15;
  int low_batt_off_pct   = 20;
};

class EventDetector {
public:
  explicit EventDetector(const EventConfig& cfg = EventConfig()) : c_(cfg) {}

  void imu(uint32_t t_ms, float ax, float ay, float az, float gx, float gy, float gz);
  void micLevel(uint32_t t_ms, float db);
  void setMicMuted(uint32_t t_ms, bool muted);
  void battery(uint32_t t_ms, int pct, bool charging);
  void keyPressed(uint32_t t_ms);
  void typedMessage(uint32_t t_ms);
  void tick(uint32_t t_ms);

  bool poll(Event* out);
  uint32_t dropped() const { return dropped_; }

  bool held() const { return motion_ == Motion::Held; }
  float tiltDeg() const { return tilt_deg_; }
  float noiseFloorDb() const { return floor_db_; }
  uint32_t msSinceHandled(uint32_t now_ms) const {
    return handled_ever_ ? now_ms - handled_t_ : 0xFFFFFFFFu;
  }

private:
  enum class Motion : uint8_t { Unknown, Resting, Held };

  void emit(Ev e, uint32_t t, uint16_t arg = 0);
  void interaction(uint32_t t);

  EventConfig c_;

  static constexpr int QN = 16;
  Event q_[QN];
  int q_head_ = 0, q_len_ = 0;
  uint32_t dropped_ = 0;

  bool imu_init_ = false;
  uint32_t imu_t_ = 0;
  float g_[3] = {0, 0, 1};
  float rest_[3] = {0, 0, 1};
  Motion motion_ = Motion::Unknown;
  uint32_t moving_since_ = 0, still_since_ = 0;
  bool moving_ = false, still_ = false;
  uint32_t last_motion_ = 0;
  bool move_seen_ = false;
  uint8_t still_fired_ = 0;
  float tilt_deg_ = 0;
  bool tilt_armed_ = true;
  uint32_t tilt_since_ = 0;
  bool tilt_over_ = false;
  float shake_s_ = 0;
  uint32_t handled_t_ = 0;
  bool handled_ever_ = false;
  uint32_t shake_last_ = 0;
  bool shake_fired_ = false;
  bool bump_pending_ = false;
  uint32_t bump_t_ = 0;
  uint32_t bump_last_ = 0;
  bool bump_fired_ = false;

  bool mic_init_ = false;
  uint32_t mic_t_ = 0;
  float floor_db_ = -60.0f;
  bool muted_ = false;
  uint32_t unmuted_at_ = 0;
  bool unmuted_once_ = false;
  bool burst_ = false;
  uint32_t burst_start_ = 0;
  uint32_t core_start_ = 0, core_last_ = 0;
  float burst_peak_ = 0;
  uint32_t last_active_ = 0;
  bool active_ever_ = false;
  uint32_t quiet_before_ = 0;
  bool clap_pending_ = false;
  uint32_t clap_end_ = 0, clap_start_ = 0;
  uint32_t loud_last_above_ = 0;
  uint32_t last_key_any_ = 0;
  bool key_any_ever_ = false;
  bool loud_fired_ = false;
  uint32_t loud_since_ = 0;
  bool loud_over_ = false;
  uint32_t loud_last_ = 0;
  bool loud_ever_ = false;
  uint32_t clap_last_ = 0;
  bool clap_ever_ = false;
  uint32_t last_sound_ = 0;
  uint8_t quiet_fired_ = 0;

  uint32_t key_last_ = 0;
  bool key_ever_ = false;
  uint32_t last_interaction_ = 0;
  bool interacted_ = false;
  bool batt_armed_ = true;
};

}  // namespace pet
