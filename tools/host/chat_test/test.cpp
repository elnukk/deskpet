// Multi-turn regression test: drives the real firmware main.cpp (copied in as
// main_fw.cpp by run.sh) through a scripted chat with text-only UI stubs.
// run.sh builds it with KV reuse off and on and requires identical transcripts.
// Virtual time charges the measured on-device cost per forward pass.
#include <stdint.h>
#include <stdio.h>
#include <string>
#include <fstream>
#include "llm.h"
#include "M5Unified.h"
#include "keyboard/Keyboard.h"
uint64_t g_sim_us = 0;
static uint32_t g_rng = 1;
uint32_t esp_random() { g_rng = g_rng * 1664525u + 1013904223u; return g_rng; }
Keyboard_Class::KeysState Keyboard_Class::pending;
bool Keyboard_Class::has_pending = false;
StubM5 M5;
static int n_fwd = 0, n_pre = 0;
static float* cnt_forward_at(Transformer* t, int tok, int slot, int ap) {
  n_fwd++; g_sim_us += 196000; return llm_forward_at(t, tok, slot, ap); }
static void cnt_prefill_at(Transformer* t, int tok, int slot, int ap) {
  n_pre++; g_sim_us += 145000; llm_prefill_at(t, tok, slot, ap); }
#define app_main firmware_app_main
#define llm_forward_at cnt_forward_at
#define llm_prefill_at cnt_prefill_at
#include "main_fw.cpp"
#undef llm_forward_at
#undef llm_prefill_at

int main(int argc, char** argv) {
  // usage: test SCRIPT [temp] [seed]
  float temp = argc > 2 ? atof(argv[2]) : 0.0f;
  uint64_t seed = argc > 3 ? strtoull(argv[3], 0, 10) : 1;
  initModel();
  loadPack();      // the built-in pack, read from packs/newborn (no SD on the host)
  settings.temp = temp;
  llm_build_sampler(&sampler, transformer.config.vocab_size, temp, settings.top_p, seed);
  std::ifstream in(argv[1]);
  std::string line;
  int total_fwd = 0;
  std::string tag = " calm";
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#') continue;
    if (line == "/new") { historyClear(); printf("--- /new\n"); continue; }
    if (line.rfind("/mode ", 0) == 0) { settings.mode = atoi(line.c_str() + 6); printf("--- mode %d\n", settings.mode); continue; }
    if (line.rfind("/max ", 0) == 0) { settings.max_reply = atoi(line.c_str() + 5); printf("--- max %d\n", settings.max_reply); continue; }
    // /tag <words>: the pet state for the following typed turns (default " calm")
    if (line.rfind("/tag ", 0) == 0) { tag = " " + line.substr(5); printf("--- tag%s\n", tag.c_str()); continue; }
    n_fwd = n_pre = 0;
    if (line.rfind("/ev ", 0) == 0) {
      // /ev <mood> <event>: an event-only turn, as speakPending() starts it
      std::string ev_tag = " " + line.substr(4);
      beginGeneration("", ev_tag, EVENT_REPLY_MAX);
      while (gen.active) stepGeneration();
      printf("* Bot%s:\n  %s\n", ev_tag.c_str(), ui.bot.c_str());
    } else {
      beginGeneration(line, settings.mode == M_CHAT ? tag : std::string());
      while (gen.active) stepGeneration();
      printf("> %s\n  %s\n", line.c_str(), ui.bot.c_str());
    }
    fprintf(stderr, "    [start=%d n_prompt=%d read=%d in %.1fs | prefill=%d full=%d | ctx_len=%d]\n",
            gen.start, gen.n_prompt, ui.last_read, ui.last_read_ms / 1000.0, n_pre, n_fwd, ctx_len);
    total_fwd += n_pre + n_fwd;
  }
  fprintf(stderr, "TOTAL forwards: %d   virtual device time: %.1fs\n", total_fwd, g_sim_us / 1e6);
}
