// Picks the mood from events using a pack's rules (the model never does),
// and gives the model a prompt tag such as " sleepy shaken".
#pragma once
#include <stdint.h>
#include "events.h"
#include "pack.h"

namespace pet {

struct Response {
  bool  matched;
  bool  speak;
  bool  mood_changed;
  Chirp chirp;
};

class MoodEngine {
public:
  void begin(const Pack* pack, uint32_t now_ms, uint32_t seed = 1);

  Response onEvent(const Event& e, uint32_t now_ms);
  bool tick(uint32_t now_ms);

  int         mood() const { return mood_; }
  const char* moodName() const { return p_->moods[mood_].name; }
  Face        face(uint32_t now_ms) const;
  Chirp       takeChirp();

  float       drive(int i) const { return v_[i]; }
  const Pack* pack() const { return p_; }

  // " <mood>[ <event word>]". consume=true: the model hears the event once.
  int promptTag(char* out, int cap, uint32_t now_ms, bool consume);

private:
  int  pickMood() const;
  bool setMood(int m, uint32_t now_ms, bool force);
  void drift(uint32_t now_ms);
  float rand01();

  const Pack* p_ = nullptr;
  float v_[MAX_DRIVES] = {0};
  uint32_t t_ = 0;
  int  mood_ = 0;
  uint32_t mood_since_ = 0;
  Face face_ = Face::Neutral;
  uint32_t face_until_ = 0;
  bool face_override_ = false;
  Chirp pending_chirp_ = Chirp::None;
  const char* word_ = nullptr;
  uint32_t word_t_ = 0;
  uint32_t spoke_t_ = 0;
  bool spoke_ever_ = false;
  uint32_t rng_ = 1;
};

} 
