// JSON reader
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace pet {

class JsonReader {
public:
  enum Type : uint8_t { Null, Bool, Number, String, Array, Object, Invalid };

  JsonReader(const char* text, size_t len);

  Type peek();

  bool beginObject();
  bool nextKey(char* key, size_t cap);
  bool beginArray();
  bool nextItem();

  bool readString(char* out, size_t cap);
  bool readNumber(double* out);
  bool readBool(bool* out);
  bool readNull();
  bool skip();

  bool finish();

  bool ok() const { return err_ == nullptr; }
  const char* error() const { return err_; }
  int line() const { return err_line_; }
  int col() const { return err_col_; }

  void fail(const char* msg);

private:
  static constexpr int MAX_DEPTH = 16;
  void ws();
  bool expect(char c);
  bool str(char* out, size_t cap);   

  const char* s_;
  size_t n_, i_ = 0;
  bool first_[MAX_DEPTH];
  char kind_[MAX_DEPTH];             
  int depth_ = 0;
  const char* err_ = nullptr;
  int err_line_ = 0, err_col_ = 0;
};

}  
