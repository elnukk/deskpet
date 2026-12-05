// Behavior pack: drives, reactions to events, and moods (the first whose
// drive ranges all match wins). Schema: packs/pack.schema.json.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "events.h"

namespace pet {

enum class Face : uint8_t {
  Neutral, Happy, Sad, Sleepy, Surprised, Angry, Curious, Love, Dizzy, Scared, Count
};
enum class Chirp : uint8_t {
  None, Hmm, Happy, Sad, Surprised, Sleepy, Question, Alarm, Purr, Count
};
const char* faceName(Face f);
const char* chirpName(Chirp c);
bool faceFromName(const char* s, Face* out);
bool chirpFromName(const char* s, Chirp* out);
bool evFromName(const char* s, Ev* out);

constexpr int PACK_SCHEMA = 1;
constexpr int MAX_DRIVES = 8;
constexpr int MAX_MOODS = 16;
constexpr int MAX_REACTIONS = 32;
constexpr int NAME_LEN = 16;
constexpr int TEXT_LEN = 48;
constexpr size_t MAX_PACK_BYTES = 12 * 1024;

struct Drive {
  char  name[NAME_LEN];
  float start, baseline;
  float half_life_s;               // 0 = never
};

struct Range { float lo, hi; };

struct Mood {
  char  name[NAME_LEN];
  Face  face;
  Chirp chirp;
  uint8_t n_cond;
  uint8_t cond_drive[MAX_DRIVES];
  Range cond[MAX_DRIVES];
};

struct Reaction {
  Ev       ev;
  int16_t  arg;                    // -1 = any
  float    delta[MAX_DRIVES];
  Face     face;
  bool     has_face;
  uint16_t face_ms;
  Chirp    chirp;
  float    speak;                  // probability
  char     word[NAME_LEN];         // "" = none
};

struct Pack {
  int  schema;
  char id[NAME_LEN];
  char name[TEXT_LEN];
  char version[NAME_LEN];
  char license[TEXT_LEN];
  char data_license[TEXT_LEN];
  char data_provenance[TEXT_LEN * 2];

  uint32_t mood_min_ms;
  uint32_t speak_cooldown_ms;
  uint32_t event_word_ms;

  int n_drives, n_moods, n_reactions;
  Drive    drives[MAX_DRIVES];
  Mood     moods[MAX_MOODS];
  Reaction reactions[MAX_REACTIONS];

  int driveIndex(const char* name) const;
};

// path is like "reactions.shaken.speak".
struct PackDiag {
  virtual void error(const char* path, const char* msg, int line, int col) = 0;
  virtual void warning(const char* path, const char* msg, int line, int col) = 0;
  virtual ~PackDiag() {}
};

// Returns the number of errors
int packParse(const char* text, size_t len, Pack* out, PackDiag* diag);

void packMinimal(Pack* out);

} 
