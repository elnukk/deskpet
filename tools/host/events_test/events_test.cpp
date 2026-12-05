// Host unit tests for main/pet/events.cpp, driven by synthetic sensor traces.
//
//   tools/host/events_test/run.sh
//
// Each test builds a trace (IMU at 50 Hz, mic blocks every 20 ms, unless the
// test says otherwise), feeds it to a fresh EventDetector, and checks the exact
// list of events that came out. Noise is a fixed-seed LCG, so runs are
// deterministic. Real traces recorded with the firmware's /trace command can be
// replayed with the separate events_replay tool.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <functional>
#include <string>
#include <vector>
#include "pet/events.h"

using namespace pet;

static int g_fail = 0, g_pass = 0;

struct Rng {
  uint32_t s = 12345;
  float uni() { s = s * 1664525u + 1013904223u; return (s >> 8) / 16777216.0f; }  // [0,1)
  float sym(float a) { return (uni() * 2 - 1) * a; }                               // [-a,a)
};

struct Sim {
  EventDetector d;
  uint32_t t = 1000;
  std::vector<Event> evs;
  Rng rng;
  explicit Sim(const EventConfig& c = EventConfig()) : d(c) {}

  void drain() { Event e; while (d.poll(&e)) evs.push_back(e); }

  // IMU: gravity direction tilted `deg` from +z toward +x, plus extra linear
  // accel (g) and gyro (deg/s), plus sensor noise.
  void imu(float deg, float lin_x = 0, float lin_z = 0, float gyro = 0,
           float acc_noise = 0.004f, float gyro_noise = 0.4f) {
    float r = deg / 57.29578f;
    d.imu(t, sinf(r) + lin_x + rng.sym(acc_noise), rng.sym(acc_noise),
          cosf(r) + lin_z + rng.sym(acc_noise),
          gyro + rng.sym(gyro_noise), rng.sym(gyro_noise), rng.sym(gyro_noise));
    drain();
  }
  void mic(float db) { d.micLevel(t, db + rng.sym(1.0f)); drain(); }

  // Run for `ms`, calling f() every `step` ms (time advances before each call).
  void run(uint32_t ms, uint32_t step, const std::function<void()>& f) {
    for (uint32_t e = 0; e < ms; e += step) { t += step; f(); }
  }
  void rest(uint32_t ms, float deg = 0, uint32_t step = 20) { run(ms, step, [&] { imu(deg); }); }
  void quiet(uint32_t ms, float db = -75, uint32_t step = 20) { run(ms, step, [&] { mic(db); }); }

  std::string names() const {
    std::string s;
    for (auto& e : evs) {
      if (!s.empty()) s += " ";
      s += evName(e.type);
      if (e.type == Ev::StillFor || e.type == Ev::QuietFor || e.type == Ev::UserReturned)
        s += "(" + std::to_string(e.arg) + ")";
    }
    return s;
  }
};

#define EXPECT_EVENTS(sim, want)                                                   \
  do {                                                                             \
    std::string got = (sim).names();                                               \
    if (got == (want)) g_pass++;                                                   \
    else { g_fail++; printf("  FAIL %s:%d\n    want: [%s]\n    got:  [%s]\n",      \
                            __func__, __LINE__, (want), got.c_str()); }            \
  } while (0)

#define EXPECT(cond)                                                               \
  do { if (cond) g_pass++; else { g_fail++;                                        \
       printf("  FAIL %s:%d  %s\n", __func__, __LINE__, #cond); } } while (0)

// A lift: rotating ~60 deg/s while accelerating upward, then held with
// hand tremor (never still enough to count as put down).
static void lift(Sim& s, uint32_t step = 20) {
  float deg = 0;
  s.run(600, step, [&] { deg += 60.0f * step / 1000.0f; s.imu(deg, 0.1f, 0.25f, 60); });
  s.run(3000, step, [&] { s.imu(deg, 0, 0, 0, 0.03f, 10.0f); });
}

// --------------------------------------------------------------- motion ---

static void test_rest_is_silent() {
  Sim s;
  s.run(60000, 20, [&] { s.imu(0); s.mic(-75); });
  EXPECT_EVENTS(s, "");
}

static void test_pickup_then_putdown() {
  Sim s;
  s.rest(3000);
  lift(s);
  EXPECT_EVENTS(s, "picked_up tilted");   // held at ~36 deg from the desk orientation
  EXPECT(s.d.held());
  s.rest(2500, 36);
  EXPECT_EVENTS(s, "picked_up tilted put_down");
  EXPECT(!s.d.held());
}

static void test_held_tremor_is_not_putdown() {
  Sim s;
  s.rest(3000);
  lift(s);
  s.run(20000, 20, [&] { s.imu(36, 0, 0, 0, 0.03f, 10.0f); });
  EXPECT_EVENTS(s, "picked_up tilted");
}

static void test_bump() {
  Sim s;
  s.rest(3000);
  s.run(40, 20, [&] { s.imu(0, 1.5f); });   // 40 ms knock
  s.rest(2000);
  EXPECT_EVENTS(s, "bumped");
}

static void test_bump_cooldown() {
  Sim s;
  s.rest(3000);
  for (int i = 0; i < 3; i++) {               // three knocks 300 ms apart
    s.run(40, 20, [&] { s.imu(0, 1.5f); });
    s.rest(260);
  }
  s.rest(2000);
  EXPECT_EVENTS(s, "bumped");
}

static void test_shake() {
  Sim s;
  s.rest(3000);
  lift(s);
  float ph = 0;
  s.run(1500, 20, [&] { ph += 2 * 3.14159f * 5 * 0.02f; s.imu(36, 1.5f * sinf(ph), 0, 200); });
  s.run(3000, 20, [&] { s.imu(36, 0, 0, 0, 0.03f, 10.0f); });
  EXPECT_EVENTS(s, "picked_up tilted shaken");
}

static void test_long_shake_respects_cooldown() {
  Sim s;
  s.rest(3000);
  lift(s);
  float ph = 0;
  s.run(3500, 20, [&] { ph += 2 * 3.14159f * 5 * 0.02f; s.imu(36, 1.5f * sinf(ph), 0, 200); });
  EXPECT_EVENTS(s, "picked_up tilted shaken shaken");   // ~0.3 s and ~2.3 s in
}

// traces/session4_shake.csv: a hard shake swings between ~1 and ~4 g of
// linear acceleration without ever dropping low between strokes, so it can't
// be counted stroke by stroke. Its rattle reads -29..-40 dBFS at the mic,
// as loud as a shout, and must not become loud_noise.
static void test_hard_shake_with_rattle() {
  Sim s;
  s.quiet(3000);
  s.rest(3000);
  lift(s);
  float ph = 0;
  s.run(1500, 20, [&] {
    ph += 2 * 3.14159f * 5 * 0.02f;
    s.imu(36, 2.5f + 1.5f * sinf(ph), 0, 300);
    s.mic(-33);
  });
  s.run(3000, 20, [&] { s.imu(36, 0, 0, 0, 0.03f, 10.0f); s.mic(-72); });
  EXPECT_EVENTS(s, "picked_up tilted shaken");
}

// A shout right after the device has been put back down still counts.
static void test_loud_after_handling() {
  Sim s;
  s.quiet(3000);
  s.rest(3000);
  s.run(600, 20, [&] { s.quiet(20, -34); });   // shout while resting
  EXPECT_EVENTS(s, "loud_noise");
}

static void test_slow_tilt_on_desk() {
  Sim s;
  s.rest(3000);
  float deg = 0;
  s.run(3000, 20, [&] { deg += 15.0f * 0.02f; s.imu(deg, 0, 0, 15); });   // to 45 deg
  s.rest(2000, deg);
  EXPECT_EVENTS(s, "tilted");
  s.run(3000, 20, [&] { deg -= 15.0f * 0.02f; s.imu(deg, 0, 0, -15); });  // back to 0
  s.rest(1000, deg);
  s.run(3000, 20, [&] { deg += 15.0f * 0.02f; s.imu(deg, 0, 0, 15); });  // and again
  s.rest(2000, deg);
  EXPECT_EVENTS(s, "tilted tilted");
}

static void test_still_for() {
  Sim s;
  s.rest(3000);
  s.rest(31 * 60000, 0, 1000);   // 1 Hz samples: detection is timestamp-driven
  EXPECT_EVENTS(s, "still_for(5) still_for(30)");
  lift(s);
  s.rest(2500, 36);
  s.rest(6 * 60000, 36, 1000);
  EXPECT_EVENTS(s, "still_for(5) still_for(30) picked_up tilted put_down still_for(5)");
}

// While the model generates, the firmware samples once per token.
static void test_pickup_at_generation_rate() {
  Sim s;
  s.rest(3000);
  lift(s, 180);
  EXPECT_EVENTS(s, "picked_up tilted");
}

// ---------------------------------------------------------------- sound ---
// Levels are from Cardputer ADV recordings (traces/session2_mic.csv): quiet
// room ~-75 dBFS; a clap is one sharp block (-26) decaying over ~60 ms; a
// shouted "hey" holds ~-33 for ~280 ms; key clicks are -40..-53 blips right
// after each key event; speech syllables are short bursts every 100-400 ms.

static constexpr float FLOOR = -75;

static void clap(Sim& s, float peak = -26) {
  float tail[] = {peak, peak - 12, peak - 32};
  for (float d : tail) { s.t += 20; s.mic(d); }
}

static void test_loud_noise() {
  Sim s;
  s.quiet(5000, FLOOR);
  s.quiet(300, -33);             // "hey!"
  s.quiet(2000, FLOOR);
  EXPECT_EVENTS(s, "loud_noise");
}

static void test_loud_once_per_stretch() {
  Sim s;
  s.quiet(5000, FLOOR);
  s.quiet(10000, -30);           // ten seconds of loud music
  EXPECT_EVENTS(s, "loud_noise");
}

static void test_clap() {
  Sim s;
  s.quiet(5000, FLOOR);
  clap(s);
  s.quiet(1000, FLOOR);
  EXPECT_EVENTS(s, "clap");
}

static void test_quiet_clap_is_ignored() {
  Sim s;
  s.quiet(5000, FLOOR);
  clap(s, -45);                  // a tap across the room
  s.quiet(1000, FLOOR);
  EXPECT_EVENTS(s, "");
}

static void test_clap_series() {
  Sim s;
  s.quiet(5000, FLOOR);
  for (int i = 0; i < 5; i++) { clap(s); s.quiet(340, FLOOR); }   // every 400 ms
  s.quiet(1000, FLOOR);
  EXPECT_EVENTS(s, "clap clap clap clap clap");
}

static void test_double_clap_cooldown() {
  EventConfig c;
  c.clap_cooldown_ms = 500;
  Sim s(c);
  s.quiet(5000, FLOOR);
  clap(s); s.quiet(340, FLOOR);  // 400 ms apart, inside the cooldown: one clap
  clap(s); s.quiet(1000, FLOOR);
  EXPECT_EVENTS(s, "clap");
}

static void test_typing_is_not_clapping() {
  Sim s;
  s.quiet(5000, FLOOR);
  for (int i = 0; i < 12; i++) {                 // 12 keys, ~250 ms apart
    s.t += 10; s.mic(-30);                       // press click (loud, close)
    s.d.keyPressed(s.t); s.drain();              // the loop sees the key a bit later
    s.quiet(100, FLOOR);
    s.mic(-42);                                  // release click
    s.quiet(120, FLOOR);
  }
  s.quiet(1000, FLOOR);
  int sound = 0;
  for (auto& e : s.evs) sound += e.type == Ev::Clap || e.type == Ev::LoudNoise;
  EXPECT(sound == 0);
}

static void test_speech_is_neither() {
  Sim s;
  s.quiet(5000, FLOOR);
  Rng r;
  // Five seconds of conversational speech: syllables of 60-200 ms at -50..-41
  // (measured in traces/session2 and session3) with 40-250 ms gaps.
  uint32_t end = s.t + 5000;
  while (s.t < end) {
    uint32_t syl = 60 + (uint32_t)(r.uni() * 140);
    float lvl = -50 + r.uni() * 9;
    s.quiet(syl, lvl);
    s.quiet(40 + (uint32_t)(r.uni() * 210), FLOOR + 5);
  }
  s.quiet(1000, FLOOR);
  EXPECT_EVENTS(s, "");
}

// traces/session3_labeled.csv: a noisier, echoey room (floor ~-66). Claps
// peak at -12..-18 but the echo keeps the level 15+ dB above the floor for
// ~120 ms, longer than a clap's allowed duration if the whole burst counted.
static void test_clap_with_echo_tail() {
  Sim s;
  s.quiet(5000, -66);
  float b[] = {-27, -17, -39, -43, -47, -50, -54, -57, -58};   // measured, 20 ms blocks
  for (float d : b) { s.t += 20; s.mic(d); }
  s.quiet(1000, -66);
  EXPECT_EVENTS(s, "clap");
}

// Same room: talking at -43 holds 22 dB above the floor (loud for a
// floor-relative threshold) but is quieter than -38 at the mic; a close
// shout at -34 is loud.
static void test_talk_vs_shout_in_noisy_room() {
  Sim s;
  s.quiet(5000, -66);
  for (int i = 0; i < 6; i++) { s.quiet(250, -43); s.quiet(150, -62); }
  s.quiet(2000, -66);
  EXPECT_EVENTS(s, "");
  float hey[] = {-58, -52, -43, -35, -34, -34, -35, -37, -40, -42, -43, -44, -46, -50, -57};
  for (float d : hey) { s.t += 20; s.mic(d); }
  s.quiet(1000, -66);
  EXPECT_EVENTS(s, "loud_noise");
}

static void test_mute_ignores_own_sound() {
  Sim s;
  s.quiet(5000, FLOOR);
  s.d.setMicMuted(s.t, true);
  s.quiet(1000, -20);            // the pet's own voice
  s.d.setMicMuted(s.t, false);
  s.quiet(100, -30);             // speaker tail inside the grace period
  s.quiet(2000, FLOOR);
  EXPECT_EVENTS(s, "");
}

static void test_floor_adapts_to_steady_noise() {
  Sim s;
  s.quiet(5000, FLOOR);
  s.quiet(5 * 60000, -55, 100);  // a fan: +20 dB, never loud
  EXPECT(s.d.noiseFloorDb() > -60);
  clap(s, -15);                  // a clap over the fan
  s.quiet(1000, -55);
  EXPECT_EVENTS(s, "clap");
}

static void test_quiet_for() {
  Sim s;
  s.quiet(31 * 60000, FLOOR, 500);
  EXPECT_EVENTS(s, "quiet_for(5) quiet_for(30)");
}

// ------------------------------------------------ keys, presence, battery ---

static void test_keys_and_return() {
  Sim s;
  s.d.keyPressed(s.t); s.drain();
  s.t += 500;  s.d.keyPressed(s.t); s.drain();     // inside cooldown
  s.t += 4000; s.d.keyPressed(s.t); s.drain();
  s.t += 100;  s.d.typedMessage(s.t); s.drain();
  EXPECT_EVENTS(s, "key_pressed key_pressed typed_message");
  s.t += 11 * 60000; s.d.keyPressed(s.t); s.drain();
  EXPECT_EVENTS(s, "key_pressed key_pressed typed_message key_pressed user_returned(11)");
}

static void test_ambient_does_not_count_as_presence() {
  Sim s;
  s.d.keyPressed(s.t); s.drain();
  s.quiet(12 * 60000, FLOOR, 500);
  s.quiet(400, -30);                 // loud noise: ambient, not a person
  s.quiet(4000, FLOOR);              // (and the next key press comes later)
  s.d.keyPressed(s.t); s.drain();    // ...but a key press is
  EXPECT_EVENTS(s, "key_pressed quiet_for(5) loud_noise key_pressed user_returned(12)");
}

static void test_low_battery_hysteresis() {
  Sim s;
  int seq[] = {40, 16, 15, 14, 16, 15, 19, 21, 15};
  for (int p : seq) { s.t += 5000; s.d.battery(s.t, p, false); s.drain(); }
  EXPECT_EVENTS(s, "low_battery low_battery");
  s.t += 5000; s.d.battery(s.t, 22, true);  s.drain();  // charging re-arms...
  s.t += 5000; s.d.battery(s.t, 10, true);  s.drain();  // ...but no alert while charging
  s.t += 5000; s.d.battery(s.t, -1, false); s.drain();  // unknown is ignored
  EXPECT_EVENTS(s, "low_battery low_battery");
}

static void test_queue_overflow_keeps_newest() {
  EventDetector d;
  for (int i = 0; i < 20; i++) d.typedMessage(1000 + i);
  EXPECT(d.dropped() == 4);
  Event e; int n = 0; uint32_t first = 0;
  while (d.poll(&e)) { if (!n) first = e.t_ms; n++; }
  EXPECT(n == 16 && first == 1004);
}

int main() {
  void (*tests[])() = {
    test_rest_is_silent, test_pickup_then_putdown, test_held_tremor_is_not_putdown,
    test_bump, test_bump_cooldown, test_shake, test_long_shake_respects_cooldown, test_hard_shake_with_rattle,
    test_loud_after_handling,
    test_slow_tilt_on_desk, test_still_for, test_pickup_at_generation_rate,
    test_loud_noise, test_loud_once_per_stretch, test_clap, test_quiet_clap_is_ignored,
    test_clap_series, test_double_clap_cooldown, test_typing_is_not_clapping,
    test_speech_is_neither, test_clap_with_echo_tail, test_talk_vs_shout_in_noisy_room,
    test_mute_ignores_own_sound, test_floor_adapts_to_steady_noise, test_quiet_for,
    test_keys_and_return, test_ambient_does_not_count_as_presence,
    test_low_battery_hysteresis, test_queue_overflow_keeps_newest,
  };
  for (auto t : tests) t();
  printf("%s: %d checks passed, %d failed\n", g_fail ? "FAIL" : "PASS", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
