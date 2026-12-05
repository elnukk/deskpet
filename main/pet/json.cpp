#include "json.h"
#include <stdlib.h>
#include <string.h>

namespace pet {

JsonReader::JsonReader(const char* text, size_t len) : s_(text), n_(len) {
  if (n_ >= 3 && (uint8_t)s_[0] == 0xEF && (uint8_t)s_[1] == 0xBB && (uint8_t)s_[2] == 0xBF)
    i_ = 3;
  while (n_ > 0 && s_[n_ - 1] == '\0') n_--;
}

void JsonReader::fail(const char* msg) {
  if (err_) return;
  err_ = msg;
  err_line_ = 1;
  err_col_ = 1;
  for (size_t k = 0; k < i_ && k < n_; k++) {
    if (s_[k] == '\n') { err_line_++; err_col_ = 1; }
    else err_col_++;
  }
}

void JsonReader::ws() {
  while (i_ < n_) {
    char c = s_[i_];
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r') i_++;
    else break;
  }
}

bool JsonReader::expect(char c) {
  if (err_) return false;
  ws();
  if (i_ < n_ && s_[i_] == c) { i_++; return true; }
  static char msg[] = "expected 'x'";
  msg[10] = c;
  fail(msg);
  return false;
}

JsonReader::Type JsonReader::peek() {
  if (err_) return Invalid;
  ws();
  if (i_ >= n_) return Invalid;
  switch (s_[i_]) {
    case '{': return Object;
    case '[': return Array;
    case '"': return String;
    case 't': case 'f': return Bool;
    case 'n': return Null;
    default:
      if (s_[i_] == '-' || (s_[i_] >= '0' && s_[i_] <= '9')) return Number;
      return Invalid;
  }
}

bool JsonReader::beginObject() {
  if (peek() != Object) { fail("expected an object"); return false; }
  if (depth_ >= MAX_DEPTH) { fail("nested too deeply"); return false; }
  i_++;
  kind_[depth_] = '{';
  first_[depth_++] = true;
  return true;
}

bool JsonReader::beginArray() {
  if (peek() != Array) { fail("expected an array"); return false; }
  if (depth_ >= MAX_DEPTH) { fail("nested too deeply"); return false; }
  i_++;
  kind_[depth_] = '[';
  first_[depth_++] = true;
  return true;
}

bool JsonReader::nextKey(char* key, size_t cap) {
  if (err_ || depth_ == 0 || kind_[depth_ - 1] != '{') { fail("not in an object"); return false; }
  ws();
  if (i_ < n_ && s_[i_] == '}') { i_++; depth_--; return false; }
  if (!first_[depth_ - 1] && !expect(',')) return false;
  first_[depth_ - 1] = false;
  ws();
  if (i_ >= n_ || s_[i_] != '"') { fail("expected a key string"); return false; }
  if (!str(key, cap)) return false;
  return expect(':');
}

bool JsonReader::nextItem() {
  if (err_ || depth_ == 0 || kind_[depth_ - 1] != '[') { fail("not in an array"); return false; }
  ws();
  if (i_ < n_ && s_[i_] == ']') { i_++; depth_--; return false; }
  if (!first_[depth_ - 1] && !expect(',')) return false;
  first_[depth_ - 1] = false;
  return true;
}

static int hexv(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool JsonReader::str(char* out, size_t cap) {
  i_++;  
  size_t o = 0;
  auto put = [&](char c) -> bool {
    if (!out) return true;
    if (o + 1 >= cap) { fail("string too long"); return false; }
    out[o++] = c;
    return true;
  };
  while (i_ < n_) {
    char c = s_[i_++];
    if (c == '"') {
      if (out) out[o] = '\0';
      return true;
    }
    if ((uint8_t)c < 0x20) { i_--; fail("control character in string"); return false; }
    if (c != '\\') { if (!put(c)) return false; continue; }
    if (i_ >= n_) break;
    char e = s_[i_++];
    switch (e) {
      case '"': case '\\': case '/': if (!put(e)) return false; break;
      case 'b': if (!put('\b')) return false; break;
      case 'f': if (!put('\f')) return false; break;
      case 'n': if (!put('\n')) return false; break;
      case 'r': if (!put('\r')) return false; break;
      case 't': if (!put('\t')) return false; break;
      case 'u': {
        if (i_ + 4 > n_) { fail("bad \\u escape"); return false; }
        uint32_t cp = 0;
        for (int k = 0; k < 4; k++) {
          int h = hexv(s_[i_ + k]);
          if (h < 0) { fail("bad \\u escape"); return false; }
          cp = cp * 16 + h;
        }
        i_ += 4;
        if (cp >= 0xD800 && cp <= 0xDBFF && i_ + 6 <= n_ && s_[i_] == '\\' && s_[i_ + 1] == 'u') {
          uint32_t lo = 0;
          bool good = true;
          for (int k = 0; k < 4; k++) {
            int h = hexv(s_[i_ + 2 + k]);
            if (h < 0) { good = false; break; }
            lo = lo * 16 + h;
          }
          if (good && lo >= 0xDC00 && lo <= 0xDFFF) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            i_ += 6;
          }
        }
        if (cp < 0x80) { if (!put((char)cp)) return false; }
        else if (cp < 0x800) {
          if (!put((char)(0xC0 | (cp >> 6))) || !put((char)(0x80 | (cp & 0x3F)))) return false;
        } else if (cp < 0x10000) {
          if (!put((char)(0xE0 | (cp >> 12))) || !put((char)(0x80 | ((cp >> 6) & 0x3F))) ||
              !put((char)(0x80 | (cp & 0x3F)))) return false;
        } else {
          if (!put((char)(0xF0 | (cp >> 18))) || !put((char)(0x80 | ((cp >> 12) & 0x3F))) ||
              !put((char)(0x80 | ((cp >> 6) & 0x3F))) || !put((char)(0x80 | (cp & 0x3F))))
            return false;
        }
        break;
      }
      default: i_--; fail("bad escape in string"); return false;
    }
  }
  fail("unterminated string");
  return false;
}

bool JsonReader::readString(char* out, size_t cap) {
  if (peek() != String) { fail("expected a string"); return false; }
  return str(out, cap);
}

bool JsonReader::readNumber(double* out) {
  if (peek() != Number) { fail("expected a number"); return false; }
  size_t st = i_, k = i_;
  if (k < n_ && s_[k] == '-') k++;
  if (k < n_ && s_[k] == '0') k++;
  else if (k < n_ && s_[k] >= '1' && s_[k] <= '9') { while (k < n_ && s_[k] >= '0' && s_[k] <= '9') k++; }
  else { fail("bad number"); return false; }
  if (k < n_ && s_[k] == '.') {
    k++;
    if (!(k < n_ && s_[k] >= '0' && s_[k] <= '9')) { i_ = k; fail("bad number"); return false; }
    while (k < n_ && s_[k] >= '0' && s_[k] <= '9') k++;
  }
  if (k < n_ && (s_[k] == 'e' || s_[k] == 'E')) {
    k++;
    if (k < n_ && (s_[k] == '+' || s_[k] == '-')) k++;
    if (!(k < n_ && s_[k] >= '0' && s_[k] <= '9')) { i_ = k; fail("bad number"); return false; }
    while (k < n_ && s_[k] >= '0' && s_[k] <= '9') k++;
  }
  char buf[40];
  size_t len = k - st;
  if (len >= sizeof buf) { fail("number too long"); return false; }
  memcpy(buf, s_ + st, len);
  buf[len] = '\0';
  i_ = k;
  if (out) *out = strtod(buf, nullptr);
  return true;
}

bool JsonReader::readBool(bool* out) {
  if (peek() != Bool) { fail("expected true or false"); return false; }
  if (n_ - i_ >= 4 && !memcmp(s_ + i_, "true", 4)) { i_ += 4; if (out) *out = true; return true; }
  if (n_ - i_ >= 5 && !memcmp(s_ + i_, "false", 5)) { i_ += 5; if (out) *out = false; return true; }
  fail("expected true or false");
  return false;
}

bool JsonReader::readNull() {
  if (peek() == Null && n_ - i_ >= 4 && !memcmp(s_ + i_, "null", 4)) { i_ += 4; return true; }
  fail("expected null");
  return false;
}

bool JsonReader::skip() {
  int base = depth_;
  do {
    switch (peek()) {
      case Null:   if (!readNull()) return false; break;
      case Bool:   if (!readBool(nullptr)) return false; break;
      case Number: if (!readNumber(nullptr)) return false; break;
      case String: if (!str(nullptr, 0)) return false; break;
      case Object: if (!beginObject()) return false; break;
      case Array:  if (!beginArray()) return false; break;
      default: fail("expected a value"); return false;
    }
    // Advance to the next value inside any container we are skipping through.
    while (depth_ > base) {
      if (kind_[depth_ - 1] == '{') {
        if (nextKey(nullptr, 0)) break;      
      } else {
        if (nextItem()) break;
      }
      if (err_) return false;
    }
  } while (depth_ > base);
  return !err_;
}

bool JsonReader::finish() {
  if (err_) return false;
  ws();
  if (depth_ != 0) { fail("unclosed object or array"); return false; }
  if (i_ != n_) { fail("unexpected text after the end"); return false; }
  return true;
}

}  
