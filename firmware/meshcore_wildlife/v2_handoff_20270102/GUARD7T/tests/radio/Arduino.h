#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
struct Print {
  void print(const char*) {}
  void println(const char*) {}
  template<typename... Args> void printf(const char*,Args...) {}
};
Print Serial;
uint32_t nowMs=0;
uint32_t millis() { return nowMs; }
