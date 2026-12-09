// A main() for the fuzz targets where libFuzzer isn't used (see fuzz_support.h):
//   replay_web seeds/web docs/contract          run every file (dirs: their files), once
//   replay_web -runs=20000 -seed=1 seeds/web    also mutate them that many times: a small
//                                               random fuzzer for machines without libFuzzer
// A failing input is written to crash-<target>-<n> (and the target aborts).
#include <algorithm>
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <sys/stat.h>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size);

static std::string read_all(const std::string& p) {
  std::string s;
  FILE* f = fopen(p.c_str(), "rb");
  if (!f) return s;
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
  fclose(f);
  return s;
}

static void add_path(const std::string& p, std::vector<std::string>* out) {
  struct stat st;
  if (stat(p.c_str(), &st) != 0) { fprintf(stderr, "replay: no such file %s\n", p.c_str()); exit(2); }
  if (!S_ISDIR(st.st_mode)) { out->push_back(read_all(p)); return; }
  DIR* d = opendir(p.c_str());
  std::vector<std::string> names;
  while (struct dirent* e = readdir(d)) if (e->d_name[0] != '.') names.push_back(e->d_name);
  closedir(d);
  std::sort(names.begin(), names.end());
  for (const std::string& n : names) add_path(p + "/" + n, out);
}

static uint64_t g_rng;
static uint64_t rnd() { g_rng ^= g_rng >> 12; g_rng ^= g_rng << 25; g_rng ^= g_rng >> 27; return g_rng * 2685821657736338717ULL; }

// Byte flips, inserts of interesting bytes, deletions, duplications and splices.
static std::string mutate(std::string s, const std::vector<std::string>& pool) {
  static const char* bits[] = {",", "\n", "\r\n", "\"", "\xFF", "\x1e", "0", "-1", "1e9", "nan",
                               "99999999999999999999", "\xEF\xBB\xBF", "%", "{", "}", "[]", ".", ":"};
  int n = 1 + (int)(rnd() % 4);
  for (int i = 0; i < n; i++) {
    size_t at = s.empty() ? 0 : rnd() % (s.size() + 1);
    switch (rnd() % 6) {
      case 0: if (!s.empty() && at < s.size()) s[at] ^= (char)(1 << (rnd() % 8)); break;
      case 1: s.insert(at, bits[rnd() % (sizeof bits / sizeof *bits)]); break;
      case 2: if (at < s.size()) s.erase(at, 1 + rnd() % 8); break;
      case 3: if (at < s.size()) s.insert(at, s.substr(at, 1 + rnd() % 32)); break;
      case 4: { const std::string& o = pool[rnd() % pool.size()];
                if (!o.empty()) { size_t from = rnd() % o.size(); s.insert(at, o.substr(from, 1 + rnd() % 64)); } break; }
      default: if (at < s.size()) s[at] = (char)(rnd() % 256); break;
    }
  }
  if (s.size() > 8192) s.resize(8192);
  return s;
}

static void run(const std::string& in, const char* target, long n) {
  char name[64];
  snprintf(name, sizeof name, "crash-%s-%ld", target, n);
  FILE* f = fopen(name, "wb");   // kept only if the target aborts
  if (f) { fwrite(in.data(), 1, in.size(), f); fclose(f); }
  LLVMFuzzerTestOneInput((const uint8_t*)in.data(), in.size());
  remove(name);
}

int main(int argc, char** argv) {
  long runs = 0;
  uint64_t seed = 1;
  std::vector<std::string> inputs;
  const char* target = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
  if (!strncmp(target, "replay_", 7)) target += 7;
  for (int i = 1; i < argc; i++) {
    if (!strncmp(argv[i], "-runs=", 6)) runs = atol(argv[i] + 6);
    else if (!strncmp(argv[i], "-seed=", 6)) seed = strtoull(argv[i] + 6, nullptr, 10);
    else add_path(argv[i], &inputs);
  }
  if (inputs.empty()) { fprintf(stderr, "usage: %s [-runs=N] [-seed=S] <files or dirs>\n", argv[0]); return 2; }
  const size_t seeds = inputs.size();
  for (size_t i = 0; i < seeds; i++) run(inputs[i], target, -(long)i - 1);
  g_rng = seed * 0x9E3779B97F4A7C15ULL + 1;
  for (long r = 0; r < runs; r++) {
    std::string m = mutate(inputs[rnd() % inputs.size()], inputs);
    run(m, target, r);
    if (rnd() % 8 == 0) inputs.push_back(m);   // grow the pool a little
    if (inputs.size() > 4096) inputs.erase(inputs.begin() + (long)(rnd() % inputs.size()));
  }
  printf("%s: %zu seed inputs, %ld mutated runs (seed %llu): ok\n", target, seeds, runs,
         (unsigned long long)seed);
  return 0;
}
