#pragma once

#include "TcpK3ng.h"

class TcpK3ngLine {
 public:
  enum class Result { More, Ready, Invalid };

  Result feed(unsigned char byte) {
    if (byte == '\r' || byte == '\n') {
      if (invalid) {
        reset();
        return Result::Invalid;
      }
      if (!length) return Result::More;
      bytes[length] = '\0';
      length = 0;
      return Result::Ready;
    }
    if (byte == 0 || (byte < 32 && byte != '\t') || length == TcpK3ng::LineLimit) invalid = true;
    if (!invalid) bytes[length++] = static_cast<char>(byte);
    return Result::More;
  }

  void reset() { length = 0; invalid = false; }
  const char *line() const { return bytes; }

 private:
  char bytes[TcpK3ng::LineLimit + 1]{};
  size_t length = 0;
  bool invalid = false;
};
