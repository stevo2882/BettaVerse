#pragma once
// Shared helpers for the host tests (doctest). Each test binary links test_main.cpp.
//   ./build/test_store -tc="*void*"     run matching test cases
//   ./build/test_store -ltc             list test cases
#include "doctest.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <unistd.h>

// Floats close enough (absolute 1e-4), printing both values on failure.
#define CHECK_NEAR(a, b) \
  CHECK_MESSAGE(fabs((double)(a) - (double)(b)) < 1e-4, #a " = " << (double)(a) << ", expected " << (double)(b))

namespace test {

// A fresh folder under /tmp, standing in for the board's /littlefs. "" if it couldn't be made.
inline std::string temp_dir(const char* name = "aqhq") {
  std::string tmpl = std::string("/tmp/") + name + "-XXXXXX";
  char* d = mkdtemp(&tmpl[0]);
  return d ? std::string(d) : std::string();
}

inline void rm_rf(const std::string& dir) {
  if (dir.empty()) return;
  std::string cmd = "rm -rf '" + dir + "'";
  if (system(cmd.c_str()) != 0) printf("warning: could not remove %s\n", dir.c_str());
}

// Removes its folder when it goes out of scope.
struct TempDir {
  std::string path;
  explicit TempDir(const char* name = "aqhq") : path(temp_dir(name)) {}
  ~TempDir() { rm_rf(path); }
  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;
};

// Whole file as a string; "" if it can't be opened.
inline std::string read_file(const std::string& path) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return "";
  std::string s;
  char buf[512];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
  fclose(f);
  return s;
}

}  // namespace test
