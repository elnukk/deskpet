#include "mood.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace pet {

void MoodEngine::begin(const Pack* pack, uint32_t now, uint32_t seed) {
  p_ = pack;
  for (int i = 0; i < MAX_DRIVES; i++) v_[i] = i < p_->n_drives ? p_->drives[i].start : 0;
  t_ = now;
  mood_ = pickMood();
  mood_since_ = now;
  face_override_ = false;
  pending_chirp_ = Chirp::None;
  word_ = nullptr;
  spoke_ever_ = false;
  rng_ = seed ? seed : 1;
}

float MoodEngine::rand01() {
  rng_ ^= rng_ << 13;
  rng_ ^= rng_ >> 17;
  rng_ ^= rng_ << 5;
  return (rng_ >> 8) * (1.0f / 16777216.0f);
}

void MoodEngine::drift(uint32_t now) {
  float dt = (float)(now - t_) / 1000.0f;
  t_ = now;
  if (dt <= 0) return;
  for (int i = 0; i < p_->n_drives; i++) {
    const Drive& d = p_->drives[i];
    if (d.half_life_s <= 0) continue;
    float k = expf(-0.6931472f * dt / d.half_life_s);
    v_[i] = d.baseline + (v_[i] - d.baseline) * k;
  }
}

int MoodEngine::pickMood() const {
  for (int m = 0; m < p_->n_moods; m++) {
    const Mood& md = p_->moods[m];
    bool all = true;
    for (int c = 0; c < md.n_cond && all; c++) {
      float v = v_[md.cond_drive[c]];
      all = v >= md.cond[c].lo && v <= md.cond[c].hi;
    }
    if (all) return m;
  }
  return p_->n_moods - 1;
}

bool MoodEngine::setMood(int m, uint32_t now, bool force) {
  if (m == mood_) return false;
  // Hold a mood a minimum time so drift doesn't flicker it; events don't wait.
  if (!force && now - mood_since_ < p_->mood_min_ms) return false;
  mood_ = m;
  mood_since_ = now;
  if (p_->moods[m].chirp != Chirp::None) pending_chirp_ = p_->moods[m].chirp;
  return true;
}

bool MoodEngine::tick(uint32_t now) {
  drift(now);
  return setMood(pickMood(), now, false);
}

Response MoodEngine::onEvent(const Event& e, uint32_t now) {
  Response r = {false, false, false, Chirp::None};
  drift(now);
  // Prefer an exact "event:arg" reaction over the plain "event" one
  const Reaction* rx = nullptr;
  for (int i = 0; i < p_->n_reactions; i++) {
    const Reaction& c = p_->reactions[i];
    if (c.ev != e.type) continue;
    if (c.arg == (int)e.arg) { rx = &c; break; }
    if (c.arg < 0 && !rx) rx = &c;
  }
  if (!rx) return r;
  r.matched = true;
  for (int i = 0; i < p_->n_drives; i++) {
    float v = v_[i] + rx->delta[i];
    v_[i] = v < 0 ? 0 : (v > 1 ? 1 : v);
  }
  if (rx->has_face) {
    face_ = rx->face;
    face_until_ = now + rx->face_ms;
    face_override_ = true;
  }
  if (rx->word[0]) { word_ = rx->word; word_t_ = now; }
  r.mood_changed = setMood(pickMood(), now, true);
  // The event's chirp wins over the new mood's
  if (rx->chirp != Chirp::None) r.chirp = rx->chirp;
  else if (r.mood_changed) r.chirp = p_->moods[mood_].chirp;
  pending_chirp_ = Chirp::None;
  if (rx->speak > 0 && (!spoke_ever_ || now - spoke_t_ >= p_->speak_cooldown_ms) &&
      rand01() < rx->speak) {
    r.speak = true;
    spoke_ever_ = true;
    spoke_t_ = now;
  }
  return r;
}

Face MoodEngine::face(uint32_t now) const {
  if (face_override_ && (int32_t)(face_until_ - now) > 0) return face_;
  return p_->moods[mood_].face;
}

Chirp MoodEngine::takeChirp() {
  Chirp c = pending_chirp_;
  pending_chirp_ = Chirp::None;
  return c;
}

int MoodEngine::promptTag(char* out, int cap, uint32_t now, bool consume) {
  if (cap <= 0) return 0;
  const char* w = (word_ && now - word_t_ <= p_->event_word_ms) ? word_ : nullptr;
  int n = w ? snprintf(out, cap, " %s %s", moodName(), w) : snprintf(out, cap, " %s", moodName());
  if (consume) word_ = nullptr;
  return n < cap ? n : cap - 1;
}

}  
