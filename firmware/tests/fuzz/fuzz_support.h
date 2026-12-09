#pragma once
// Shared by the fuzz targets (fuzz_*.cpp). Each target defines LLVMFuzzerTestOneInput and is
// built two ways (tests/CMakeLists.txt):
//   replay_<name>  with replay_main.cpp: runs seed files (host tests, every PR), or mutates
//                  them for a while (-runs=N) where libFuzzer isn't available (Apple clang)
//   fuzz_<name>    with libFuzzer + ASan + UBSan (-DFUZZ=ON, clang on Linux; nightly CI)
// A failed FUZZ_CHECK aborts, so both report it as a crash with the input that caused it.
#include "store.h"
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#define FUZZ_CHECK(cond)                                                                   \
  do {                                                                                     \
    if (!(cond)) {                                                                         \
      fprintf(stderr, "fuzz check failed: %s (%s:%d)\n", #cond, __FILE__, __LINE__);       \
      abort();                                                                             \
    }                                                                                      \
  } while (0)

namespace fuzz {

inline const Now NOW = {true, 1767283200, 7, 5000};   // 2026-01-01T16:00:00Z, boot 7

inline int remove_one(const char* p, const struct stat*, int, struct FTW*) { return remove(p); }

// One folder per process, emptied for each input; removed at exit.
inline std::string& base_dir() {
  static std::string dir;
  if (dir.empty()) {
    char tmpl[] = "/tmp/aqhq-fuzz-XXXXXX";
    if (!mkdtemp(tmpl)) { perror("mkdtemp"); abort(); }
    dir = tmpl;
    atexit([] { nftw(base_dir().c_str(), remove_one, 16, FTW_DEPTH | FTW_PHYS); });
  }
  return dir;
}

// An empty storage folder with an empty log/ in it.
inline const std::string& fresh_dir() {
  const std::string& d = base_dir();
  nftw((d + "/log").c_str(), remove_one, 16, FTW_DEPTH | FTW_PHYS);
  mkdir((d + "/log").c_str(), 0755);
  return d;
}

inline void write_file(const std::string& path, const uint8_t* data, size_t n) {
  FILE* f = fopen(path.c_str(), "wb");
  if (!f) { perror(path.c_str()); abort(); }
  if (n) fwrite(data, 1, n, f);
  fclose(f);
}

}  // namespace fuzz
