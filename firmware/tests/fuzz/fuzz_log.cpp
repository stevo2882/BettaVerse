// Fuzz target: loading a log (store.cpp). The input is up to two log segments, split at the
// first 0xFF byte (00000001.log, 00000002.log), as a bad flash or a power cut could leave
// them. The store must open them, answer every read, append after whatever tail is there,
// and load the same records again after a restart.
#include "fuzz_support.h"
#include "api.h"
#include <string.h>
#include <vector>

static bool count_entry(const Entry& e, void* ctx) {
  FUZZ_CHECK(e.id.seg >= 1 && e.id.line >= 1);
  FUZZ_CHECK(e.type == 'R' || e.type == 'C');
  if (e.type == 'R') FUZZ_CHECK(e.metric >= 0 && e.metric < M_COUNT);
  ++*(uint32_t*)ctx;
  return true;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const std::string& base = fuzz::fresh_dir();
  const uint8_t* cut = (const uint8_t*)memchr(data, 0xFF, size);
  size_t first = cut ? (size_t)(cut - data) : size;
  fuzz::write_file(base + "/log/00000001.log", data, first);
  if (cut) fuzz::write_file(base + "/log/00000002.log", cut + 1, size - first - 1);

  Store s;
  if (!s.open(base.c_str())) return 0;
  const Store::Stats st = s.stats();

  Snapshot snap;
  s.snapshot(fuzz::NOW, &snap);
  std::vector<Entry> v;
  s.recent('R', -1, 50, &v);
  FUZZ_CHECK(v.size() <= 50);
  for (int m = 0; m < M_COUNT; m++) {
    s.recent('R', m, 10, &v);
    for (const Entry& e : v) FUZZ_CHECK(e.metric == m);
    Trend t;
    s.trend(fuzz::NOW, m, 90 * 86400, &t);
  }
  s.recent('C', -1, 50, &v);
  for (const Entry& e : v) FUZZ_CHECK(e.type == 'C');
  uint32_t live = 0, all = 0;
  s.for_each(count_entry, &live);
  s.for_each(count_entry, &all, true);
  FUZZ_CHECK(live <= all);
  FUZZ_CHECK(all <= st.records);

  // Appending after any tail works, and a restart sees the same log plus the new reading.
  EntryId id;
  FUZZ_CHECK(s.add_reading(fuzz::NOW, M_PH, 7.1f, "manual", "fuzz", "fuzz-1", &id) == AddStatus::Stored);
  struct Find { EntryId id; bool found; } find = {id, false};
  s.for_each([](const Entry& e, void* ctx) {
    Find* f = (Find*)ctx;
    if (e.id.seg == f->id.seg && e.id.line == f->id.line) f->found = e.type == 'R' && e.metric == M_PH;
    return true;
  }, &find);
  FUZZ_CHECK(find.found);   // (recent() sorts by time, and the log may hold future times)
  Store again;
  FUZZ_CHECK(again.open(base.c_str()));
  FUZZ_CHECK(again.stats().records == s.stats().records);
  FUZZ_CHECK(again.add_reading(fuzz::NOW, M_PH, 7.1f, "manual", "fuzz", "fuzz-1") == AddStatus::Duplicate);
  return 0;
}
