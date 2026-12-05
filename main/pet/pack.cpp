#include "pack.h"
#include "json.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace pet {

static const char* const kFaces[] = {
  "neutral", "happy", "sad", "sleepy", "surprised", "angry", "curious", "love", "dizzy", "scared",
};
static const char* const kChirps[] = {
  "none", "hmm", "happy", "sad", "surprised", "sleepy", "question", "alarm", "purr",
};
static_assert(sizeof(kFaces) / sizeof(kFaces[0]) == (int)Face::Count, "face names");
static_assert(sizeof(kChirps) / sizeof(kChirps[0]) == (int)Chirp::Count, "chirp names");

const char* faceName(Face f) { return (int)f < (int)Face::Count ? kFaces[(int)f] : "?"; }
const char* chirpName(Chirp c) { return (int)c < (int)Chirp::Count ? kChirps[(int)c] : "?"; }

bool faceFromName(const char* s, Face* out) {
  for (int i = 0; i < (int)Face::Count; i++)
    if (!strcmp(s, kFaces[i])) { *out = (Face)i; return true; }
  return false;
}
bool chirpFromName(const char* s, Chirp* out) {
  for (int i = 0; i < (int)Chirp::Count; i++)
    if (!strcmp(s, kChirps[i])) { *out = (Chirp)i; return true; }
  return false;
}
bool evFromName(const char* s, Ev* out) {
  for (int i = 0; i < (int)Ev::Count; i++)
    if (!strcmp(s, evName((Ev)i))) { *out = (Ev)i; return true; }
  return false;
}

int Pack::driveIndex(const char* nm) const {
  for (int i = 0; i < n_drives; i++)
    if (!strcmp(drives[i].name, nm)) return i;
  return -1;
}

namespace {

// Events whose arg can be matched ("still_for:30")
bool evHasArg(Ev e) {
  return e == Ev::StillFor || e == Ev::QuietFor || e == Ev::LowBattery || e == Ev::UserReturned;
}

// One lowercase word 
bool isWord(const char* s) {
  if (!*s) return false;
  for (; *s; s++)
    if (*s < 'a' || *s > 'z') return false;
  return true;
}

bool isIdent(const char* s) {  // drive names and pack ids
  if (!*s) return false;
  for (; *s; s++)
    if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '_' || *s == '-'))
      return false;
  return true;
}

struct Ctx {
  JsonReader& r;
  PackDiag* d;
  Pack* p;
  int errors = 0;
  char path[96];
  size_t plen = 0;

  Ctx(JsonReader& rr, PackDiag* dd, Pack* pp) : r(rr), d(dd), p(pp) { path[0] = '\0'; }

  size_t push(const char* seg) {
    size_t old = plen;
    int n = snprintf(path + plen, sizeof path - plen, "%s%s", plen ? "." : "", seg);
    if (n > 0) plen = plen + (size_t)n < sizeof path ? plen + n : sizeof path - 1;
    return old;
  }
  void pop(size_t old) { plen = old; path[plen] = '\0'; }

  void err(const char* msg) {
    errors++;
    if (d) d->error(path, msg, r.line(), r.col());
  }
  void warn(const char* msg) {
    if (d) d->warning(path, msg, r.line(), r.col());
  }
  bool syntax() {
    if (r.ok()) return false;
    errors++;
    if (d) d->error(path, r.error(), r.line(), r.col());
    return true;
  }

  bool num(double* v) { return r.readNumber(v); }
  bool numIn(float* out, double lo, double hi) {
    double v;
    if (!r.readNumber(&v)) return false;
    if (!(v >= lo && v <= hi)) {
      char m[64];
      snprintf(m, sizeof m, "must be between %g and %g", lo, hi);
      err(m);
    }
    *out = (float)v;
    return true;
  }
  // 1 = read, 0 = bad value (reported), -1 = syntax error
  int string(char* out, size_t cap) {
    out[0] = '\0';
    if (r.peek() != JsonReader::String) { err("must be a string"); return r.skip() ? 0 : -1; }
    char tmp[256];
    if (!r.readString(tmp, sizeof tmp)) return -1;
    if (strlen(tmp) >= cap) {
      char m[48];
      snprintf(m, sizeof m, "too long (at most %d characters)", (int)cap - 1);
      err(m);
      return 0;
    }
    memcpy(out, tmp, strlen(tmp) + 1);
    return 1;
  }
  bool unknownKey() {
    warn("unknown key (ignored)");
    return r.skip();
  }
};

bool parseDrives(Ctx& c) {
  if (c.r.peek() != JsonReader::Object) { c.err("must be an object of drives"); return c.r.skip(); }
  c.r.beginObject();
  char key[40];
  while (c.r.nextKey(key, sizeof key)) {
    size_t o = c.push(key);
    if (c.p->n_drives >= MAX_DRIVES) {
      c.err("too many drives (at most 6)");
      if (!c.r.skip()) return false;
      c.pop(o);
      continue;
    }
    Drive& dr = c.p->drives[c.p->n_drives];
    memset(&dr, 0, sizeof dr);
    if (strlen(key) >= NAME_LEN) c.err("drive name too long (at most 15 characters)");
    else if (!isIdent(key)) c.err("drive name: use lowercase letters, digits, _ or -");
    else if (c.p->driveIndex(key) >= 0) c.err("duplicate drive");
    snprintf(dr.name, sizeof dr.name, "%s", key);
    dr.start = 0.5f; dr.baseline = 0.5f; dr.half_life_s = 0;
    bool has_start = false, has_base = false;
    if (c.r.peek() != JsonReader::Object) {
      c.err("must be an object like {\"start\": 0.5, \"baseline\": 0.5, \"half_life_s\": 600}");
      if (!c.r.skip()) return false;
    } else {
      c.r.beginObject();
      char k2[32];
      while (c.r.nextKey(k2, sizeof k2)) {
        size_t o2 = c.push(k2);
        bool ok;
        if (!strcmp(k2, "start")) { ok = c.numIn(&dr.start, 0, 1); has_start = true; }
        else if (!strcmp(k2, "baseline")) { ok = c.numIn(&dr.baseline, 0, 1); has_base = true; }
        else if (!strcmp(k2, "half_life_s")) ok = c.numIn(&dr.half_life_s, 0, 7 * 86400);
        else ok = c.unknownKey();
        if (!ok) return false;
        c.pop(o2);
      }
      if (!has_base) c.err("missing \"baseline\"");
      if (!has_start) dr.start = dr.baseline;
    }
    c.p->n_drives++;
    c.pop(o);
  }
  return c.r.ok();
}

bool parseMoods(Ctx& c) {
  if (c.r.peek() != JsonReader::Array) { c.err("must be an array of moods"); return c.r.skip(); }
  c.r.beginArray();
  int idx = 0;
  bool seen_default = false;
  while (c.r.nextItem()) {
    char seg[8];
    snprintf(seg, sizeof seg, "%d", idx++);
    size_t o = c.push(seg);
    if (c.p->n_moods >= MAX_MOODS) {
      c.err("too many moods (at most 12)");
      if (!c.r.skip()) return false;
      c.pop(o);
      continue;
    }
    Mood& m = c.p->moods[c.p->n_moods];
    memset(&m, 0, sizeof m);
    bool has_name = false, has_face = false;
    if (c.r.peek() != JsonReader::Object) {
      c.err("must be an object like {\"name\": \"happy\", \"face\": \"happy\"}");
      if (!c.r.skip()) return false;
      c.pop(o);
      continue;
    }
    c.r.beginObject();
    char k[32];
    while (c.r.nextKey(k, sizeof k)) {
      size_t o2 = c.push(k);
      if (!strcmp(k, "name")) {
        int s = c.string(m.name, sizeof m.name);
        if (s < 0) return false;
        if (s > 0 && !isWord(m.name)) c.err("must be one lowercase word (a-z)");
        has_name = true;
      } else if (!strcmp(k, "face") || !strcmp(k, "chirp")) {
        char v[24];
        int s = c.string(v, sizeof v);
        if (s < 0) return false;
        if (s > 0 && (k[0] == 'f' ? !faceFromName(v, &m.face) : !chirpFromName(v, &m.chirp)))
          c.err(k[0] == 'f' ? "unknown face (see packs/pack.schema.json)" : "unknown chirp (see packs/pack.schema.json)");
        if (k[0] == 'f') has_face = true;
      } else if (!strcmp(k, "when")) {
        if (c.r.peek() != JsonReader::Object) {
          c.err("must be an object like {\"energy\": [0, 0.3]}");
          if (!c.r.skip()) return false;
        } else {
          c.r.beginObject();
          char dn[40];
          while (c.r.nextKey(dn, sizeof dn)) {
            size_t o3 = c.push(dn);
            int di = c.p->driveIndex(dn);
            if (di < 0) c.err("not a drive defined in \"drives\"");
            Range rg = {0, 1};
            if (c.r.peek() != JsonReader::Array) {
              c.err("must be a range [low, high]");
              if (!c.r.skip()) return false;
            } else {
              c.r.beginArray();
              int n = 0;
              while (c.r.nextItem()) {
                float v;
                if (!c.numIn(&v, 0, 1)) return false;
                if (n == 0) rg.lo = v; else if (n == 1) rg.hi = v;
                n++;
              }
              if (!c.r.ok()) return false;
              if (n != 2) c.err("must be a range [low, high]");
              else if (rg.lo > rg.hi) c.err("low is greater than high");
            }
            if (di >= 0 && m.n_cond < MAX_DRIVES) {
              m.cond_drive[m.n_cond] = (uint8_t)di;
              m.cond[m.n_cond++] = rg;
            }
            c.pop(o3);
          }
          if (!c.r.ok()) return false;
        }
      } else if (!c.unknownKey()) {
        return false;
      }
      if (!c.r.ok()) return false;
      c.pop(o2);
    }
    if (!c.r.ok()) return false;
    if (!has_name) c.err("missing \"name\"");
    if (!has_face) c.err("missing \"face\"");
    for (int j = 0; j < c.p->n_moods; j++)
      if (has_name && !strcmp(c.p->moods[j].name, m.name)) c.err("duplicate mood name");
    if (seen_default) c.warn("never reached: an earlier mood has no \"when\" and always matches");
    if (m.n_cond == 0) seen_default = true;
    c.p->n_moods++;
    c.pop(o);
  }
  if (!c.r.ok()) return false;
  if (c.p->n_moods == 0) c.err("at least one mood is required");
  else if (c.p->moods[c.p->n_moods - 1].n_cond != 0)
    c.err("the last mood must have no \"when\", so some mood always applies");
  return true;
}

bool parseReaction(Ctx& c, Reaction& rx) {
  if (c.r.peek() != JsonReader::Object) {
    c.err("must be an object like {\"drives\": {\"joy\": 0.1}}");
    return c.r.skip();
  }
  c.r.beginObject();
  char k[32];
  while (c.r.nextKey(k, sizeof k)) {
    size_t o = c.push(k);
    if (!strcmp(k, "drives")) {
      if (c.r.peek() != JsonReader::Object) {
        c.err("must be an object of drive changes, like {\"joy\": 0.1}");
        if (!c.r.skip()) return false;
      } else {
        c.r.beginObject();
        char dn[40];
        while (c.r.nextKey(dn, sizeof dn)) {
          size_t o2 = c.push(dn);
          int di = c.p->driveIndex(dn);
          float v;
          if (!c.numIn(&v, -1, 1)) return false;
          if (di < 0) c.err("not a drive defined in \"drives\"");
          else rx.delta[di] = v;
          c.pop(o2);
        }
        if (!c.r.ok()) return false;
      }
    } else if (!strcmp(k, "face") || !strcmp(k, "chirp")) {
      char v[24];
      int s = c.string(v, sizeof v);
      if (s < 0) return false;
      if (k[0] == 'f') {
        if (s > 0 && !faceFromName(v, &rx.face)) c.err("unknown face (see packs/pack.schema.json)");
        rx.has_face = true;
      } else if (s > 0 && !chirpFromName(v, &rx.chirp)) {
        c.err("unknown chirp (see packs/pack.schema.json)");
      }
    } else if (!strcmp(k, "face_s")) {
      float v;
      if (!c.numIn(&v, 0, 30)) return false;
      rx.face_ms = (uint16_t)lroundf(v * 1000);
    } else if (!strcmp(k, "speak")) {
      if (!c.numIn(&rx.speak, 0, 1)) return false;
    } else if (!strcmp(k, "word")) {
      int s = c.string(rx.word, sizeof rx.word);
      if (s < 0) return false;
      if (s > 0 && !isWord(rx.word)) c.err("must be one lowercase word (a-z)");
    } else if (!c.unknownKey()) {
      return false;
    }
    c.pop(o);
  }
  if (!c.r.ok()) return false;
  if (rx.has_face && rx.face_ms == 0) rx.face_ms = 1500;
  if (!rx.has_face && rx.face_ms) c.warn("\"face_s\" without \"face\" does nothing");
  return true;
}

bool parseReactions(Ctx& c) {
  if (c.r.peek() != JsonReader::Object) { c.err("must be an object keyed by event name"); return c.r.skip(); }
  c.r.beginObject();
  char key[40];
  while (c.r.nextKey(key, sizeof key)) {
    size_t o = c.push(key);
    Reaction tmp;
    memset(&tmp, 0, sizeof tmp);
    tmp.arg = -1;
    // "name" or "name:arg"
    char nm[40];
    snprintf(nm, sizeof nm, "%s", key);
    char* colon = strchr(nm, ':');
    bool good = true;
    if (colon) {
      *colon = '\0';
      const char* a = colon + 1;
      int v = 0;
      bool digits = *a != '\0';
      for (const char* q = a; *q; q++) {
        if (*q < '0' || *q > '9' || v > 9999) { digits = false; break; }
        v = v * 10 + (*q - '0');
      }
      if (!digits) { c.err("expected \"event\" or \"event:number\""); good = false; }
      tmp.arg = (int16_t)v;
    }
    if (good && !evFromName(nm, &tmp.ev)) { c.err("unknown event (see packs/pack.schema.json)"); good = false; }
    if (good && colon && !evHasArg(tmp.ev)) {
      c.err("this event has no number; use the plain event name");
      good = false;
    }
    if (good && colon && (tmp.ev == Ev::StillFor || tmp.ev == Ev::QuietFor) &&
        tmp.arg != 5 && tmp.arg != 30)
      c.warn("the firmware sends still_for/quiet_for at 5 and 30 minutes only");
    for (int j = 0; good && j < c.p->n_reactions; j++)
      if (c.p->reactions[j].ev == tmp.ev && c.p->reactions[j].arg == tmp.arg) {
        c.err("duplicate reaction");
        good = false;
      }
    if (!parseReaction(c, tmp)) return false;
    if (good) {
      if (c.p->n_reactions >= MAX_REACTIONS) c.err("too many reactions (at most 32)");
      else c.p->reactions[c.p->n_reactions++] = tmp;
    }
    c.pop(o);
  }
  return c.r.ok();
}

bool parseSettings(Ctx& c) {
  if (c.r.peek() != JsonReader::Object) { c.err("must be an object"); return c.r.skip(); }
  c.r.beginObject();
  char k[32];
  while (c.r.nextKey(k, sizeof k)) {
    size_t o = c.push(k);
    float v;
    bool ok = true;
    if (!strcmp(k, "mood_min_s")) { ok = c.numIn(&v, 0, 600); c.p->mood_min_ms = (uint32_t)lroundf(v * 1000); }
    else if (!strcmp(k, "speak_cooldown_s")) { ok = c.numIn(&v, 0, 3600); c.p->speak_cooldown_ms = (uint32_t)lroundf(v * 1000); }
    else if (!strcmp(k, "event_word_s")) { ok = c.numIn(&v, 0, 600); c.p->event_word_ms = (uint32_t)lroundf(v * 1000); }
    else ok = c.unknownKey();
    if (!ok) return false;
    c.pop(o);
  }
  return c.r.ok();
}

bool parseTrainingData(Ctx& c) {
  if (c.r.peek() != JsonReader::Object) { c.err("must be an object with \"license\" and \"provenance\""); return c.r.skip(); }
  c.r.beginObject();
  char k[32];
  bool has_l = false, has_p = false;
  while (c.r.nextKey(k, sizeof k)) {
    size_t o = c.push(k);
    if (!strcmp(k, "license")) { has_l = true; if (c.string(c.p->data_license, sizeof c.p->data_license) < 0) return false; }
    else if (!strcmp(k, "provenance")) { has_p = true; if (c.string(c.p->data_provenance, sizeof c.p->data_provenance) < 0) return false; }
    else if (!c.unknownKey()) return false;
    c.pop(o);
  }
  if (!c.r.ok()) return false;
  if (!has_l || !c.p->data_license[0]) c.err("training data must declare its \"license\"");
  if (!has_p || !c.p->data_provenance[0]) c.err("training data must declare its \"provenance\" (where it came from)");
  return true;
}

}  

int packParse(const char* text, size_t len, Pack* p, PackDiag* diag) {
  memset(p, 0, sizeof *p);
  p->mood_min_ms = 3000;
  p->speak_cooldown_ms = 20000;
  p->event_word_ms = 30000;

  if (len > MAX_PACK_BYTES) {
    if (diag) diag->error("", "pack file is too large (at most 12 KB)", 0, 0);
    return 1;
  }

  // Pass 1: drives, so moods and reactions can refer to them in any order
  {
    JsonReader r(text, len);
    Ctx c(r, diag, p);
    if (!r.beginObject()) { c.syntax(); return c.errors; }
    char key[40];
    bool found = false;
    while (r.nextKey(key, sizeof key)) {
      if (!strcmp(key, "drives")) {
        size_t o = c.push("drives");
        if (!parseDrives(c)) { c.syntax(); return c.errors; }
        c.pop(o);
        found = true;
      } else if (!r.skip()) break;
    }
    if (!r.finish()) { c.syntax(); return c.errors; }
    if (c.errors) return c.errors;
    if (!found || p->n_drives == 0) {
      if (diag) diag->error("drives", "at least one drive is required", 0, 0);
      return 1;
    }
  }

  // Pass 2: everything else
  JsonReader r(text, len);
  Ctx c(r, diag, p);
  r.beginObject();
  char key[40];
  bool has_schema = false;
  while (r.nextKey(key, sizeof key)) {
    size_t o = c.push(key);
    bool ok = true;
    if (!strcmp(key, "schema")) {
      double v;
      ok = c.num(&v);
      if (ok) { p->schema = (int)v; has_schema = true; }
      if (ok && v != PACK_SCHEMA) c.err("unsupported schema version (this firmware reads schema 1)");
    } else if (!strcmp(key, "id")) {
      ok = c.string(p->id, sizeof p->id) >= 0;
      if (ok && p->id[0] && !isIdent(p->id)) c.err("use lowercase letters, digits, _ or -");
    } else if (!strcmp(key, "name")) {
      ok = c.string(p->name, sizeof p->name) >= 0;
    } else if (!strcmp(key, "version")) {
      ok = c.string(p->version, sizeof p->version) >= 0;
    } else if (!strcmp(key, "license")) {
      ok = c.string(p->license, sizeof p->license) >= 0;
    } else if (!strcmp(key, "description") || !strcmp(key, "$schema")) {
      ok = r.skip();   // for people and editors only
    } else if (!strcmp(key, "authors")) {
      if (r.peek() != JsonReader::Array) { c.err("must be an array of strings"); ok = r.skip(); }
      else {
        r.beginArray();
        while (r.nextItem()) {
          if (r.peek() != JsonReader::String) c.err("must be an array of strings");
          if (!r.skip()) break;
        }
        ok = r.ok();
      }
    } else if (!strcmp(key, "drives")) {
      ok = r.skip();   // pass 1
    } else if (!strcmp(key, "moods")) {
      ok = parseMoods(c);
    } else if (!strcmp(key, "reactions")) {
      ok = parseReactions(c);
    } else if (!strcmp(key, "settings")) {
      ok = parseSettings(c);
    } else if (!strcmp(key, "training_data")) {
      ok = parseTrainingData(c);
    } else {
      ok = c.unknownKey();
    }
    if (!ok || !r.ok()) { c.syntax(); return c.errors; }
    c.pop(o);
  }
  if (!r.finish()) { c.syntax(); return c.errors; }

  if (!has_schema) { c.errors++; if (diag) diag->error("schema", "missing (use \"schema\": 1)", 0, 0); }
  if (!p->id[0]) { c.errors++; if (diag) diag->error("id", "missing", 0, 0); }
  if (!p->name[0]) { c.errors++; if (diag) diag->error("name", "missing", 0, 0); }
  if (!p->license[0]) {
    c.errors++;
    if (diag) diag->error("license", "missing (packs are MIT or CC0-1.0, see packs/pack.schema.json)", 0, 0);
  } else if (strcmp(p->license, "MIT") && strcmp(p->license, "CC0-1.0")) {
    if (diag) diag->warning("license", "packs shared in this repo should be MIT or CC0-1.0", 0, 0);
  }
  if (p->n_moods == 0 && !c.errors) {
    c.errors++;
    if (diag) diag->error("moods", "missing", 0, 0);
  }
  return c.errors;
}

void packMinimal(Pack* p) {
  memset(p, 0, sizeof *p);
  p->schema = PACK_SCHEMA;
  snprintf(p->id, sizeof p->id, "minimal");
  snprintf(p->name, sizeof p->name, "Minimal (fallback)");
  snprintf(p->version, sizeof p->version, "1");
  snprintf(p->license, sizeof p->license, "CC0-1.0");
  p->mood_min_ms = 3000;
  p->speak_cooldown_ms = 60000;
  p->event_word_ms = 30000;
  p->n_drives = 1;
  snprintf(p->drives[0].name, NAME_LEN, "energy");
  p->drives[0].start = p->drives[0].baseline = 0.5f;
  p->n_moods = 1;
  snprintf(p->moods[0].name, NAME_LEN, "calm");
  p->moods[0].face = Face::Neutral;
}

}  
