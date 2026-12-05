// Host tests for the JSON reader, pack loader/validator and mood engine
// (main/pet/json.cpp, pack.cpp, mood.cpp). No hardware, no model.
//   tools/host/mood_test/run.sh
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include "pet/json.h"
#include "pet/mood.h"
#include "pet/pack.h"

using namespace pet;

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, ...)                                              \
  do {                                                                \
    if (cond) g_pass++;                                               \
    else { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__);      \
           printf(__VA_ARGS__); printf("\n"); }                       \
  } while (0)

struct Collect : PackDiag {
  std::vector<std::string> errs, warns;
  void error(const char* p, const char* m, int, int) override { errs.push_back(std::string(p) + ": " + m); }
  void warning(const char* p, const char* m, int, int) override { warns.push_back(std::string(p) + ": " + m); }
  bool hasErr(const char* needle) const {
    for (auto& e : errs) if (e.find(needle) != std::string::npos) return true;
    return false;
  }
  bool hasWarn(const char* needle) const {
    for (auto& e : warns) if (e.find(needle) != std::string::npos) return true;
    return false;
  }
  std::string all() const { std::string s; for (auto& e : errs) s += "[" + e + "] "; return s; }
};

static std::string readFile(const char* path) {
  FILE* f = fopen(path, "rb");
  if (!f) { printf("cannot open %s\n", path); exit(2); }
  std::string s;
  char b[4096];
  size_t n;
  while ((n = fread(b, 1, sizeof b, f)) > 0) s.append(b, n);
  fclose(f);
  return s;
}

static Pack g_pack;

static int parse(const std::string& s, Collect* c) { return packParse(s.data(), s.size(), &g_pack, c); }

// A small valid pack; tests patch pieces of it.
static const char* kBase = R"({
  "schema": 1, "id": "t", "name": "T", "version": "1", "license": "MIT",
  "drives": { "energy": {"start": 0.5, "baseline": 0.5, "half_life_s": 10},
              "alarm":  {"start": 0, "baseline": 0, "half_life_s": 2} },
  "moods": [ {"name": "scared", "face": "scared", "chirp": "alarm", "when": {"alarm": [0.7, 1]}},
             {"name": "sleepy", "face": "sleepy", "when": {"energy": [0, 0.2]}},
             {"name": "calm", "face": "neutral"} ],
  "reactions": { "shaken": {"drives": {"alarm": 0.8}, "face": "dizzy", "face_s": 1, "chirp": "surprised", "word": "shaken", "speak": 1},
                 "still_for:30": {"drives": {"energy": -0.5}},
                 "still_for": {"drives": {"energy": -0.1}} },
  "settings": { "mood_min_s": 2, "speak_cooldown_s": 10, "event_word_s": 5 }
})";

static std::string patched(const char* from, const char* to) {
  std::string s = kBase;
  size_t p = s.find(from);
  if (p == std::string::npos) { printf("test bug: '%s' not in base\n", from); exit(2); }
  s.replace(p, strlen(from), to);
  return s;
}

static void testJson() {
  {
    const char* t = R"( {"a": [1, -2.5e1, true, null, {"b": "x\"\u00e9\n"}], "c": {}} )";
    JsonReader r(t, strlen(t));
    char k[8], s[16];
    double d;
    bool b;
    CHECK(r.beginObject(), "object");
    CHECK(r.nextKey(k, sizeof k) && !strcmp(k, "a"), "key a");
    CHECK(r.beginArray(), "array");
    CHECK(r.nextItem() && r.readNumber(&d) && d == 1, "1");
    CHECK(r.nextItem() && r.readNumber(&d) && d == -25, "-25");
    CHECK(r.nextItem() && r.readBool(&b) && b, "true");
    CHECK(r.nextItem() && r.readNull(), "null");
    CHECK(r.nextItem() && r.beginObject() && r.nextKey(k, sizeof k) && r.readString(s, sizeof s), "str");
    CHECK(!strcmp(s, "x\"\xc3\xa9\n"), "escapes decoded: '%s'", s);
    CHECK(!r.nextKey(k, sizeof k) && !r.nextItem(), "close inner + array");
    CHECK(r.nextKey(k, sizeof k) && !strcmp(k, "c") && r.skip(), "skip {}");
    CHECK(!r.nextKey(k, sizeof k) && r.finish(), "finish: %s", r.error() ? r.error() : "");
  }
  {
    const char* t = "{\"a\": [1, {\"b\": [2, 3]}, \"s\"], \"z\": 5}";
    JsonReader r(t, strlen(t));
    char k[4];
    double d;
    r.beginObject();
    r.nextKey(k, sizeof k);
    CHECK(r.skip(), "skip nested");
    CHECK(r.nextKey(k, sizeof k) && !strcmp(k, "z") && r.readNumber(&d) && d == 5, "after skip");
  }
  const char* bad[] = {
    "{\"a\": 1,}", "{\"a\" 1}", "{\"a\": tru}", "{\"a\": 01}", "{\"a\": \"x}", "{\"a\": [1 2]}",
    "{\"a\": 1} x", "{\"a\": 1.}", "{\"a\": \"\\q\"}",
  };
  for (const char* t : bad) {
    JsonReader r(t, strlen(t));
    char k[8];
    r.beginObject();
    while (r.nextKey(k, sizeof k)) r.skip();
    r.finish();
    CHECK(!r.ok(), "should reject: %s", t);
  }
  {
    const char* t = "{\n  \"a\": 1,\n  \"b\": oops\n}";
    JsonReader r(t, strlen(t));
    char k[8];
    r.beginObject();
    while (r.nextKey(k, sizeof k)) r.skip();
    CHECK(!r.ok() && r.line() == 3 && r.col() == 8, "error position line %d col %d", r.line(), r.col());
  }
}

static void testPackValid() {
  Collect c;
  CHECK(parse(kBase, &c) == 0, "base pack valid: %s", c.all().c_str());
  CHECK(c.warns.empty(), "base pack has no warnings");
  CHECK(g_pack.n_drives == 2 && g_pack.n_moods == 3 && g_pack.n_reactions == 3, "counts");
  CHECK(g_pack.mood_min_ms == 2000 && g_pack.speak_cooldown_ms == 10000, "settings");
  CHECK(g_pack.reactions[1].ev == Ev::StillFor && g_pack.reactions[1].arg == 30, "still_for:30");
  CHECK(g_pack.reactions[2].arg == -1, "plain still_for");
  CHECK(g_pack.reactions[0].face_ms == 1000 && g_pack.reactions[0].face == Face::Dizzy, "face");

  // Key order doesn't matter: moods before drives.
  std::string s = kBase;
  size_t d0 = s.find("\"drives\""), m0 = s.find("\"moods\"");
  std::string drives = s.substr(d0, m0 - d0);
  s.erase(d0, m0 - d0);
  size_t end = s.rfind('}');
  s.insert(end, ", " + drives.substr(0, drives.rfind(',')) + "\n");
  Collect c2;
  CHECK(parse(s, &c2) == 0, "drives after moods: %s", c2.all().c_str());

  Collect c3;
  std::string newborn = readFile("packs/newborn/pack.json");
  CHECK(parse(newborn, &c3) == 0, "newborn pack valid: %s", c3.all().c_str());
  CHECK(c3.warns.empty(), "newborn pack has no warnings");
}

static void testPackErrors() {
  struct Case { const char* from; const char* to; const char* expect; bool warn; };
  const Case cases[] = {
    {"\"schema\": 1", "\"schema\": 2", "unsupported schema", false},
    {"\"schema\": 1, ", "", "schema: missing", false},
    {"\"license\": \"MIT\"", "\"license\": \"\"", "license: missing", false},
    {"\"license\": \"MIT\"", "\"license\": \"GPL-3.0\"", "should be MIT or CC0", true},
    {"\"id\": \"t\"", "\"id\": \"Bad Id\"", "id: use lowercase", false},
    {"\"face\": \"scared\"", "\"face\": \"grinning\"", "moods.0.face: unknown face", false},
    {"\"chirp\": \"alarm\"", "\"chirp\": \"bark\"", "moods.0.chirp: unknown chirp", false},
    {"{\"name\": \"calm\", \"face\": \"neutral\"}", "{\"name\": \"calm\", \"face\": \"neutral\", \"when\": {\"energy\": [0, 1]}}",
     "last mood must have no", false},
    {", \"when\": {\"energy\": [0, 0.2]}", "", "never reached", true},
    {"{\"alarm\": [0.7, 1]}", "{\"alarm\": [0.9, 0.7]}", "low is greater", false},
    {"{\"alarm\": [0.7, 1]}", "{\"alarm\": [0.7]}", "range [low, high]", false},
    {"{\"alarm\": [0.7, 1]}", "{\"alarm\": [0.7, 2]}", "between 0 and 1", false},
    {"{\"alarm\": [0.7, 1]}", "{\"fear\": [0.7, 1]}", "when.fear: not a drive", false},
    {"\"name\": \"sleepy\"", "\"name\": \"Sleepy\"", "one lowercase word", false},
    {"\"name\": \"sleepy\"", "\"name\": \"scared\"", "duplicate mood", false},
    {"\"name\": \"sleepy\"", "\"name\": \"averyveryverylongname\"", "too long", false},
    {"\"shaken\": {", "\"shook\": {", "reactions.shook: unknown event", false},
    {"\"shaken\": {", "\"shaken:3\": {", "has no number", false},
    {"\"still_for:30\"", "\"still_for:x\"", "event:number", false},
    {"\"still_for:30\"", "\"still_for:12\"", "5 and 30 minutes", true},
    {"\"still_for\": {", "\"still_for:30\": {", "duplicate reaction", false},
    {"\"speak\": 1", "\"speak\": 1.5", "speak: must be between 0 and 1", false},
    {"{\"alarm\": 0.8}", "{\"alarm\": 0.8, \"joy\": 0.1}", "drives.joy: not a drive", false},
    {"\"word\": \"shaken\"", "\"word\": \"two words\"", "word: must be one lowercase", false},
    {"\"face_s\": 1", "\"face_s\": 99", "face_s: must be between", false},
    {"\"half_life_s\": 10", "\"half_life_s\": -1", "half_life_s: must be between", false},
    {"\"start\": 0.5, \"baseline\": 0.5,", "\"start\": 0.5,", "missing \"baseline\"", false},
    {"\"mood_min_s\": 2", "\"mood_min_s\": 2, \"colour\": 1", "settings.colour: unknown key", true},
    {"\"license\": \"MIT\",", "\"license\": \"MIT\", \"training_data\": {\"license\": \"CC0-1.0\"},",
     "must declare its \"provenance\"", false},
    {"\"version\": \"1\"", "\"version\": 1", "version: must be a string", false},
  };
  for (const Case& k : cases) {
    Collect c;
    int n = parse(patched(k.from, k.to), &c);
    if (k.warn) {
      CHECK(c.hasWarn(k.expect), "expected warning '%s' (errors: %s)", k.expect, c.all().c_str());
    } else {
      CHECK(n > 0 && c.hasErr(k.expect), "expected error '%s', got: %s", k.expect, c.all().c_str());
    }
  }
  // Syntax error reports a position.
  {
    Collect c;
    int n = parse(patched("\"speak\": 1", "\"speak\": 1,,"), &c);
    CHECK(n > 0 && !c.errs.empty(), "syntax error caught");
  }
  // Training data with both fields is accepted.
  {
    Collect c;
    int n = parse(patched("\"license\": \"MIT\",",
                          "\"license\": \"MIT\", \"training_data\": {\"license\": \"CC0-1.0\", \"provenance\": \"written by the pack author\"},"),
                  &c);
    CHECK(n == 0, "training data ok: %s", c.all().c_str());
  }
  // Not JSON at all / empty / too big.
  {
    Collect c;
    CHECK(packParse("", 0, &g_pack, &c) > 0, "empty rejected");
    std::string big(MAX_PACK_BYTES + 1, ' ');
    CHECK(packParse(big.data(), big.size(), &g_pack, &c) > 0, "oversize rejected");
  }
}

static void testMood() {
  Collect c;
  parse(kBase, &c);
  MoodEngine m;
  m.begin(&g_pack, 1000, 42);
  CHECK(!strcmp(m.moodName(), "calm"), "starts calm, got %s", m.moodName());

  Response r = m.onEvent(Event{Ev::Shaken, 0, 2000}, 2000);
  CHECK(r.matched && r.mood_changed && !strcmp(m.moodName(), "scared"), "shaken -> scared (%s)", m.moodName());
  CHECK(r.chirp == Chirp::Surprised, "the event's chirp wins over the mood's");
  CHECK(r.speak, "speak=1 speaks");
  CHECK(m.face(2500) == Face::Dizzy && m.face(3100) == Face::Scared, "brief face, then the mood's face");

  char tag[32];
  m.promptTag(tag, sizeof tag, 2500, false);
  CHECK(!strcmp(tag, " scared shaken"), "tag '%s'", tag);
  m.promptTag(tag, sizeof tag, 2500, true);
  m.promptTag(tag, sizeof tag, 2600, false);
  CHECK(!strcmp(tag, " scared"), "consumed word: '%s'", tag);

  // A second shake within the cooldown doesn't speak again.
  r = m.onEvent(Event{Ev::Shaken, 0, 3000}, 3000);
  CHECK(!r.speak, "speak cooldown");

  // Alarm (half-life 2 s, at 1.0) drifts below 0.7 after ~1 s; mood_min is 2 s
  // from the last change (t=2000 forced... and t=3000 was the same mood).
  m.tick(3500);
  CHECK(!strcmp(m.moodName(), "scared"), "still scared at 3.5 s");
  m.tick(6000);
  CHECK(!strcmp(m.moodName(), "calm"), "calm again after alarm decays, got %s", m.moodName());

  // Exact still_for:30 wins over plain still_for; drives clamp at 0.
  m.onEvent(Event{Ev::StillFor, 5, 10000}, 10000);
  CHECK(m.drive(0) > 0.35f && m.drive(0) < 0.45f, "still_for:5 uses plain reaction (%.2f)", m.drive(0));
  r = m.onEvent(Event{Ev::StillFor, 30, 10001}, 10001);
  CHECK(r.mood_changed && !strcmp(m.moodName(), "sleepy"), "still_for:30 -> sleepy (%s %.2f)", m.moodName(), m.drive(0));
  m.onEvent(Event{Ev::StillFor, 30, 10002}, 10002);
  CHECK(m.drive(0) == 0.0f, "clamped at 0");

  // Unmatched event.
  r = m.onEvent(Event{Ev::Clap, 0, 10003}, 10003);
  CHECK(!r.matched && !r.speak && r.chirp == Chirp::None, "no reaction to clap");

  // Energy drifts back up (half-life 10 s) and the mood follows via tick().
  bool back = false;
  for (uint32_t t = 10100; t < 60000; t += 100)
    if (m.tick(t)) { back = true; break; }
  CHECK(back && !strcmp(m.moodName(), "calm"), "drifted back to calm");

  // Determinism: same seed, same speech decisions.
  Collect c2;
  parse(patched("\"speak\": 1", "\"speak\": 0.5"), &c2);
  auto run = [](uint32_t seed) {
    MoodEngine e;
    e.begin(&g_pack, 0, seed);
    std::string out;
    for (int i = 1; i <= 50; i++) out += e.onEvent(Event{Ev::Shaken, 0, i * 20000u}, i * 20000u).speak ? '1' : '0';
    return out;
  };
  std::string a = run(7), b = run(7), d = run(8);
  CHECK(a == b, "same seed, same decisions");
  CHECK(a != d, "different seed, different decisions");
  int ones = 0;
  for (char ch : a) ones += ch == '1';
  CHECK(ones > 12 && ones < 38, "speak 0.5 speaks about half the time (%d/50)", ones);
}

static void testNewborn() {
  Collect c;
  std::string s = readFile("packs/newborn/pack.json");
  parse(s, &c);
  MoodEngine m;
  m.begin(&g_pack, 0, 1);
  CHECK(!strcmp(m.moodName(), "calm"), "newborn starts calm (%s)", m.moodName());
  m.onEvent(Event{Ev::Shaken, 0, 1000}, 1000);
  CHECK(!strcmp(m.moodName(), "confused"), "shaken -> confused (%s)", m.moodName());
  m.onEvent(Event{Ev::LoudNoise, 0, 30000}, 30000);
  CHECK(!strcmp(m.moodName(), "scared"), "loud -> scared (%s)", m.moodName());
  // Left alone for half an hour, then 30 min more: sleepy.
  m.onEvent(Event{Ev::StillFor, 5, 300000}, 300000);
  m.onEvent(Event{Ev::StillFor, 30, 1800000}, 1800000);
  m.tick(1800000 + 4000);
  CHECK(!strcmp(m.moodName(), "sleepy"), "alone 30 min -> sleepy (%s, energy %.2f)", m.moodName(), m.drive(0));
  m.onEvent(Event{Ev::UserReturned, 40, 2400000}, 2400000);
  CHECK(!strcmp(m.moodName(), "happy"), "user returned -> happy (%s joy %.2f)", m.moodName(), m.drive(1));
  CHECK(m.face(2400500) == Face::Love, "love face on return");
}

int main() {
  testJson();
  testPackValid();
  testPackErrors();
  testMood();
  testNewborn();
  printf("sizeof(Pack) = %zu bytes, sizeof(MoodEngine) = %zu bytes\n", sizeof(Pack), sizeof(MoodEngine));
  printf("%s: %d passed, %d failed\n", g_fail ? "FAIL" : "PASS", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
