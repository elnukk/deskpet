// validate-pack: check a behavior pack before building it into the firmware.
//
//   tools/validate-pack/build/validate-pack packs/newborn/pack.json [more.json ...]
//
// Runs the firmware's own parser (main/pet/pack.cpp), so a pack that passes
// here loads on the device. On top of that it checks what only the host can
// cheaply check: every mood name and event word must be a single token for
// the model's tokenizer when written after a space (" sleepy"), which keeps
// the prompt's state tag ("Bot sleepy shaken:") at one token per word.
//
// It also warns about mood names and event words the model was never trained
// on (packs/trained_words.json, looked up from the current directory or with
// --words FILE): they cost nothing, but the pet's replies won't reflect them.
//
// Exit status: 0 = all valid, 1 = errors, 2 = usage / unreadable file.
// --strict also fails on warnings (used by CI).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <set>
#include <string>
#include <vector>
#include "pet/json.h"
#include "llm.h"
#include "pet/mood.h"
#include "pet/pack.h"

extern "C" const uint8_t TOKENIZER_DATA[];
extern "C" const size_t  TOKENIZER_DATA_LEN;

struct Printer : pet::PackDiag {
  const char* file;
  int errors = 0, warnings = 0;
  void out(const char* kind, const char* path, const char* msg, int line, int col) {
    if (line > 0) printf("%s:%d:%d: %s: %s%s%s\n", file, line, col, kind, path, *path ? ": " : "", msg);
    else          printf("%s: %s: %s%s%s\n", file, kind, path, *path ? ": " : "", msg);
  }
  void error(const char* path, const char* msg, int line, int col) override {
    errors++;
    out("error", path, msg, line, col);
  }
  void warning(const char* path, const char* msg, int line, int col) override {
    warnings++;
    out("warning", path, msg, line, col);
  }
};

static int tokensFor(Tokenizer* tk, const char* word) {
  char buf[40];
  snprintf(buf, sizeof buf, " %s", word);
  int toks[48], n = 0;
  llm_encode(tk, buf, 0, 0, toks, &n);
  return n;
}

static std::vector<char> readFile(const char* path, bool* ok) {
  std::vector<char> text;
  FILE* fp = fopen(path, "rb");
  *ok = fp != nullptr;
  if (!fp) return text;
  char chunk[4096];
  size_t n;
  while ((n = fread(chunk, 1, sizeof chunk, fp)) > 0) text.insert(text.end(), chunk, chunk + n);
  fclose(fp);
  return text;
}

// packs/trained_words.json: {"moods": [...], "events": {"word": "...", ...}}
static bool loadTrainedWords(const char* path, std::set<std::string>* moods,
                             std::set<std::string>* events) {
  bool ok;
  std::vector<char> text = readFile(path, &ok);
  if (!ok) return false;
  pet::JsonReader r(text.data(), text.size());
  char key[32], word[32];
  r.beginObject();
  while (r.nextKey(key, sizeof key)) {
    if (!strcmp(key, "moods")) {
      r.beginArray();
      while (r.nextItem()) if (r.readString(word, sizeof word)) moods->insert(word);
    } else if (!strcmp(key, "events")) {
      r.beginObject();
      while (r.nextKey(word, sizeof word)) { events->insert(word); r.skip(); }
    } else {
      r.skip();
    }
  }
  if (!r.ok()) fprintf(stderr, "%s:%d:%d: %s\n", path, r.line(), r.col(), r.error());
  return r.ok();
}

int main(int argc, char** argv) {
  bool strict = false, quiet = false;
  const char* words_path = "packs/trained_words.json";
  bool words_given = false;
  std::vector<const char*> files;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--strict")) strict = true;
    else if (!strcmp(argv[i], "-q")) quiet = true;
    else if (!strcmp(argv[i], "--words") && i + 1 < argc) { words_path = argv[++i]; words_given = true; }
    else if (!strcmp(argv[i], "--tokens")) { files.insert(files.begin(), argv[i]); break; }
    else files.push_back(argv[i]);
  }
  if (files.empty()) {
    fprintf(stderr, "usage: validate-pack [--strict] [-q] [--words trained_words.json] pack.json [...]\n");
    return 2;
  }
  Tokenizer tk;
  if (!llm_tokenizer_from_memory(&tk, TOKENIZER_DATA, TOKENIZER_DATA_LEN, 0)) {
    fprintf(stderr, "validate-pack: embedded tokenizer failed to load\n");
    return 2;
  }

  // --tokens word...: how many tokens each word costs after a space.
  if (!strcmp(files[0], "--tokens") || (argc > 1 && !strcmp(argv[1], "--tokens"))) {
    for (int i = 2; i < argc; i++) printf("%-14s %d\n", argv[i], tokensFor(&tk, argv[i]));
    return 0;
  }

  std::set<std::string> trained_moods, trained_events;
  bool have_words = loadTrainedWords(words_path, &trained_moods, &trained_events);
  if (!have_words && words_given) {
    fprintf(stderr, "validate-pack: cannot read %s\n", words_path);
    return 2;
  }
  if (!have_words && !quiet)
    printf("note: %s not found; skipping the trained-words check (run from the repo root)\n",
           words_path);

  int status = 0;
  static pet::Pack pack;
  for (const char* f : files) {
    bool readable;
    std::vector<char> text = readFile(f, &readable);
    if (!readable) { fprintf(stderr, "%s: cannot open\n", f); status = 2; continue; }

    Printer pr;
    pr.file = f;
    pet::packParse(text.data(), text.size(), &pack, &pr);

    if (pr.errors == 0) {
      for (int m = 0; m < pack.n_moods; m++) {
        int t = tokensFor(&tk, pack.moods[m].name);
        if (t != 1) {
          char path[32], msg[96];
          snprintf(path, sizeof path, "moods.%d.name", m);
          snprintf(msg, sizeof msg, "\"%s\" is %d tokens for the model; pick a word that is 1 token",
                   pack.moods[m].name, t);
          pr.error(path, msg, 0, 0);
        }
      }
      for (int r = 0; r < pack.n_reactions; r++) {
        const pet::Reaction& rx = pack.reactions[r];
        if (!rx.word[0]) continue;
        int t = tokensFor(&tk, rx.word);
        if (t != 1) {
          char path[48], msg[96];
          if (rx.arg >= 0) snprintf(path, sizeof path, "reactions.%s:%d.word", pet::evName(rx.ev), rx.arg);
          else snprintf(path, sizeof path, "reactions.%s.word", pet::evName(rx.ev));
          snprintf(msg, sizeof msg, "\"%s\" is %d tokens for the model; pick a word that is 1 token",
                   rx.word, t);
          pr.error(path, msg, 0, 0);
        }
      }
      if (have_words) {
        for (int m = 0; m < pack.n_moods; m++) {
          if (trained_moods.count(pack.moods[m].name)) continue;
          char path[32], msg[128];
          snprintf(path, sizeof path, "moods.%d.name", m);
          snprintf(msg, sizeof msg, "\"%s\" is not a trained mood (packs/trained_words.json); "
                   "the replies won't reflect it", pack.moods[m].name);
          pr.warning(path, msg, 0, 0);
        }
        for (int r = 0; r < pack.n_reactions; r++) {
          const pet::Reaction& rx = pack.reactions[r];
          if (!rx.word[0] || trained_events.count(rx.word)) continue;
          char path[48], msg[128];
          if (rx.arg >= 0) snprintf(path, sizeof path, "reactions.%s:%d.word", pet::evName(rx.ev), rx.arg);
          else snprintf(path, sizeof path, "reactions.%s.word", pet::evName(rx.ev));
          snprintf(msg, sizeof msg, "\"%s\" is not a trained event word (packs/trained_words.json); "
                   "the replies won't reflect it", rx.word);
          pr.warning(path, msg, 0, 0);
        }
      }
      // Events the firmware can send that the pack ignores: worth knowing.
      for (int e = 0; e < (int)pet::Ev::Count; e++) {
        bool any = false;
        for (int r = 0; r < pack.n_reactions; r++) any |= (int)pack.reactions[r].ev == e;
        if (!any && !quiet) printf("%s: note: no reaction to %s\n", f, pet::evName((pet::Ev)e));
      }
    }

    if (pr.errors == 0) {
      printf("%s: OK  \"%s\" %s (%s)  %d drives, %d moods, %d reactions%s\n", f, pack.name,
             pack.version, pack.license, pack.n_drives, pack.n_moods, pack.n_reactions,
             pr.warnings ? "  (with warnings)" : "");
      if (strict && pr.warnings) status = status ? status : 1;
    } else {
      printf("%s: INVALID  %d error%s\n", f, pr.errors, pr.errors == 1 ? "" : "s");
      status = status ? status : 1;
    }
  }
  return status;
}
