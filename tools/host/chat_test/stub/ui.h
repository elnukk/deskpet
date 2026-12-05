// Text-only ChatUI stand-in for testing main.cpp's generation logic on a host.
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string>
struct ChatUI {
  std::string bot; int last_read = -1; unsigned last_read_ms = 0; float last_tps = 0;
  void begin() {}
  void status(const char*) {}
  void statusf(const char*, ...) {}
  void ready() {}
  [[noreturn]] void fatal(const char* s) { fprintf(stderr, "FATAL: %s\n", s); exit(1); }
  void showSettings(const char*, const std::string*, const std::string*, int, int) {}
  void repaint() {}
  void onChar(char) {}
  void onBackspace() {}
  std::string takeInput() { return ""; }
  void appendUser(const std::string&) {}
  void appendEvent(const std::string&) {}
  bool inputEmpty() const { return true; }
  void beginBotReply() { bot.clear(); }
  void appendBot(const char* p) { bot += p; }
  void endBotReply(int, float tps, int read, unsigned ms) { last_read = read; last_read_ms = ms; last_tps = tps; }
  void tickGenerating(int) {}
  void scrollChat(int) {}
};
