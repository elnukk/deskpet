#include "pet/events.h"
#include <math.h>

namespace pet {

static const char* const kNames[(int)Ev::Count] = {
  "picked_up", "put_down", "tilted", "shaken", "bumped", "still_for",
  "loud_noise", "quiet_for", "clap", "key_pressed", "typed_message",
  "low_battery", "user_returned",
};

const char* evName(Ev e) {
  int i = (int)e;
  return (i >= 0 && i < (int)Ev::Count) ? kNames[i] : "?";
}

// Motion gaps shorter than this still count as continuous
static constexpr uint32_t MOVE_HANGOVER_MS = 120;
static constexpr float RAD2DEG = 57.29578f;

static float clampDt(uint32_t now, uint32_t then) {
  float dt = (float)(now - then) / 1000.0f;
  return dt < 0 ? 0 : (dt > 1.0f ? 1.0f : dt);
}

static bool cooled(bool ever, uint32_t now, uint32_t last, uint32_t cd) {
  return !ever || now - last >= cd;
}

void EventDetector::emit(Ev e, uint32_t t, uint16_t arg) {
  if (q_len_ == QN) {                 // full: drop the oldest
    q_head_ = (q_head_ + 1) % QN;
    q_len_--;
    dropped_++;
  }
  q_[(q_head_ + q_len_) % QN] = Event{e, arg, t};
  q_len_++;
}

bool EventDetector::poll(Event* out) {
  if (q_len_ == 0) return false;
  *out = q_[q_head_];
  q_head_ = (q_head_ + 1) % QN;
  q_len_--;
  return true;
}

// "Someone is here". Ambient events (loud, bumped, tilted) don't count
void EventDetector::interaction(uint32_t t) {
  if (interacted_) {
    uint32_t away_ms = t - last_interaction_;
    if (away_ms >= c_.return_after_min * 60000u) {
      uint32_t min = away_ms / 60000u;
      emit(Ev::UserReturned, t, (uint16_t)(min > 65535 ? 65535 : min));
    }
  }
  last_interaction_ = t;
  interacted_ = true;
}

void EventDetector::imu(uint32_t t, float ax, float ay, float az,
                        float gx, float gy, float gz) {
  const float a[3] = {ax, ay, az};
  if (!imu_init_) {
    for (int i = 0; i < 3; i++) g_[i] = a[i];
    imu_init_ = true;
    imu_t_ = t;
    still_since_ = moving_since_ = last_motion_ = t;
  }
  float dt = clampDt(t, imu_t_);
  imu_t_ = t;
  float alpha = dt / (c_.gravity_tau_s + dt);
  // Far from 1 g is mostly knock or shake
  float am = sqrtf(ax * ax + ay * ay + az * az);
  if (fabsf(am - 1.0f) > 0.3f) alpha *= 0.05f;
  for (int i = 0; i < 3; i++) g_[i] += alpha * (a[i] - g_[i]);

  float lx = ax - g_[0], ly = ay - g_[1], lz = az - g_[2];
  float lin  = sqrtf(lx * lx + ly * ly + lz * lz);
  float gyro = sqrtf(gx * gx + gy * gy + gz * gz);

  bool raw_moving = gyro > c_.move_gyro_dps || lin > c_.move_acc_g;
  if (raw_moving) { last_motion_ = t; move_seen_ = true; }
  bool moving = move_seen_ && (t - last_motion_) <= MOVE_HANGOVER_MS;
  if (moving && !moving_) moving_since_ = (raw_moving ? t : last_motion_);
  moving_ = moving;
  bool still = gyro < c_.still_gyro_dps && lin < c_.still_acc_g;
  if (still && !still_) still_since_ = t;
  still_ = still;
  if (raw_moving) still_fired_ = 0;

  float gn = sqrtf(g_[0] * g_[0] + g_[1] * g_[1] + g_[2] * g_[2]);
  if (gn > 0.3f) {
    float d = (g_[0] * rest_[0] + g_[1] * rest_[1] + g_[2] * rest_[2]) / gn;
    d = d > 1 ? 1 : (d < -1 ? -1 : d);
    tilt_deg_ = acosf(d) * RAD2DEG;
  }
  auto setRest = [&]() {
    if (gn > 0.3f) for (int i = 0; i < 3; i++) rest_[i] = g_[i] / gn;
    tilt_deg_ = 0;
  };

  // unknown -> resting <-> held
  switch (motion_) {
    case Motion::Unknown:
      if (still && t - still_since_ >= c_.settle_ms) { motion_ = Motion::Resting; setRest(); }
      else if (moving && t - moving_since_ >= c_.pickup_ms) motion_ = Motion::Held;
      break;
    case Motion::Resting:
      if (moving && t - moving_since_ >= c_.pickup_ms) {
        motion_ = Motion::Held;
        bump_pending_ = false;              
        emit(Ev::PickedUp, t);
        interaction(t);
      }
      break;
    case Motion::Held:
      if (still && t - still_since_ >= c_.putdown_ms) {
        motion_ = Motion::Resting;
        setRest();
        tilt_armed_ = true;
        tilt_over_ = false;
        emit(Ev::PutDown, t);
      }
      break;
  }

  if (motion_ == Motion::Resting) {
    if (!bump_pending_ && lin > c_.bump_g &&
        cooled(bump_fired_, t, bump_last_, c_.bump_cooldown_ms)) {
      bump_pending_ = true;
      bump_t_ = t;
    }
    if (bump_pending_ && t - bump_t_ >= c_.bump_settle_ms) {
      bump_pending_ = false;
      if (!raw_moving) {
        emit(Ev::Bumped, t);
        bump_fired_ = true;
        bump_last_ = t;
      }
    }
  } else {
    bump_pending_ = false;
  }

  if (lin > c_.handle_g || gyro > c_.handle_dps) { handled_t_ = t; handled_ever_ = true; }

  // At most 40 ms per sample
  shake_s_ *= exp2f(-dt * 1000.0f / (float)c_.shake_leak_ms);
  if (lin > c_.shake_g) shake_s_ += dt < 0.04f ? dt : 0.04f;
  if (shake_s_ * 1000.0f >= (float)c_.shake_active_ms &&
      cooled(shake_fired_, t, shake_last_, c_.shake_cooldown_ms)) {
    emit(Ev::Shaken, t);
    shake_fired_ = true;
    shake_last_ = t;
    shake_s_ = 0;
    bump_pending_ = false;
    interaction(t);
  }

  // Tilt is judged only while calm
  if (motion_ != Motion::Unknown && gyro < c_.move_gyro_dps && lin < c_.move_acc_g) {
    bool over = tilt_deg_ > c_.tilt_on_deg;
    if (tilt_armed_ && over) {
      if (!tilt_over_) tilt_since_ = t;
      tilt_over_ = true;
      if (t - tilt_since_ >= c_.tilt_ms) {
        emit(Ev::Tilted, t, (uint16_t)tilt_deg_);
        tilt_armed_ = false;
      }
    } else {
      tilt_over_ = false;
    }
    if (!tilt_armed_ && tilt_deg_ < c_.tilt_off_deg) tilt_armed_ = true;
  }

  tick(t);
}

void EventDetector::setMicMuted(uint32_t t, bool m) {
  if (m == muted_) return;
  muted_ = m;
  burst_ = false;
  clap_pending_ = false;
  loud_over_ = loud_fired_ = false;
  if (!m) {
    unmuted_at_ = t;
    unmuted_once_ = true;
    mic_t_ = t;
  }
}

void EventDetector::micLevel(uint32_t t, float db) {
  if (muted_) return;
  if (unmuted_once_ && t - unmuted_at_ < c_.unmute_grace_ms) return;  // own sound's tail
  if (!mic_init_) {
    floor_db_ = db < c_.floor_min_db ? c_.floor_min_db : db;
    mic_init_ = true;
    mic_t_ = t;
    last_sound_ = t;
  }
  float dt = clampDt(t, mic_t_);
  mic_t_ = t;
  float rel = db - floor_db_;
  bool active = rel > c_.active_db;

  // Noise floor
  bool long_burst = burst_ && t - burst_start_ > 1000;
  if ((!burst_ || long_burst) && !loud_over_) {
    float tau = db < floor_db_ ? c_.floor_tau_down_s
              : (rel < c_.sound_db ? c_.floor_tau_up_s : 6.0f * c_.floor_tau_up_s);
    floor_db_ += (db - floor_db_) * dt / (tau + dt);
    if (floor_db_ < c_.floor_min_db) floor_db_ = c_.floor_min_db;
  }

  if (rel > c_.sound_db) { last_sound_ = t; quiet_fired_ = 0; }

  auto nearKey = [&](uint32_t a, uint32_t b) {
    return key_any_ever_ && last_key_any_ + c_.key_mask_ms >= a &&
           last_key_any_ <= b + c_.key_mask_ms;
  };

  if (active) {
    if (!burst_) {
      burst_ = true;
      burst_start_ = t;
      burst_peak_ = rel;
      core_start_ = core_last_ = t;
      quiet_before_ = active_ever_ ? t - last_active_ : 0xFFFFFFFFu;
      clap_pending_ = false;
    } else {
      // Core = blocks near the peak. A clap's core is short 
      if (rel > burst_peak_) {
        if (rel - c_.clap_core_db > burst_peak_) core_start_ = t;
        burst_peak_ = rel;
      }
      if (rel >= burst_peak_ - c_.clap_core_db) core_last_ = t;
    }
    last_active_ = t;
    active_ever_ = true;
  } else if (burst_) {
    burst_ = false;
    uint32_t dur = last_active_ - burst_start_;
    uint32_t core = core_last_ - core_start_;
    if (core <= c_.clap_max_ms && dur <= c_.clap_max_total_ms && burst_peak_ > c_.clap_db &&
        quiet_before_ >= c_.clap_pre_quiet_ms) {
      clap_pending_ = true;
      clap_start_ = burst_start_;
      clap_end_ = last_active_;
    }
  }
  if (clap_pending_ && !burst_ && t - clap_end_ >= c_.clap_post_quiet_ms) {
    clap_pending_ = false;
    if (!nearKey(clap_start_, clap_end_) &&
        cooled(clap_ever_, t, clap_last_, c_.clap_cooldown_ms)) {
      emit(Ev::Clap, t);
      clap_ever_ = true;
      clap_last_ = t;
      interaction(t);
    }
  }

  // Once per loud stretch
  bool handled = handled_ever_ && t - handled_t_ <= c_.handle_mask_ms;
  if (rel > c_.loud_db && db > c_.loud_abs_db && !handled) {
    if (!loud_over_) { loud_over_ = true; loud_since_ = t; }
    loud_last_above_ = t;
    if (!loud_fired_ && t - loud_since_ >= c_.loud_ms &&
        cooled(loud_ever_, t, loud_last_, c_.loud_cooldown_ms)) {
      emit(Ev::LoudNoise, t);
      loud_fired_ = loud_ever_ = true;
      loud_last_ = t;
    }
  } else if (loud_over_ && t - loud_last_above_ > c_.loud_dip_ms) {
    loud_over_ = loud_fired_ = false;
  }

  tick(t);
}

void EventDetector::tick(uint32_t t) {
  for (int i = 0; i < 2; i++) {
    uint32_t n = c_.still_minutes[i];
    if (imu_init_ && motion_ == Motion::Resting && n && !(still_fired_ & (1 << i)) &&
        t - last_motion_ >= n * 60000u) {
      emit(Ev::StillFor, t, (uint16_t)n);
      still_fired_ |= (1 << i);
    }
    uint32_t q = c_.quiet_minutes[i];
    if (mic_init_ && !muted_ && q && !(quiet_fired_ & (1 << i)) &&
        t - last_sound_ >= q * 60000u) {
      emit(Ev::QuietFor, t, (uint16_t)q);
      quiet_fired_ |= (1 << i);
    }
  }
}

void EventDetector::keyPressed(uint32_t t) {
  last_key_any_ = t;
  key_any_ever_ = true;
  if (cooled(key_ever_, t, key_last_, c_.key_cooldown_ms)) {
    emit(Ev::KeyPressed, t);
    key_ever_ = true;
    key_last_ = t;
  }
  interaction(t);
}

void EventDetector::typedMessage(uint32_t t) {
  emit(Ev::TypedMessage, t);
  interaction(t);
}

void EventDetector::battery(uint32_t t, int pct, bool charging) {
  if (pct < 0) return;   // unknown
  if (batt_armed_ && pct <= c_.low_batt_on_pct && !charging) {
    emit(Ev::LowBattery, t, (uint16_t)pct);
    batt_armed_ = false;
  } else if (!batt_armed_ && (pct >= c_.low_batt_off_pct || charging)) {
    batt_armed_ = true;
  }
}

}  
