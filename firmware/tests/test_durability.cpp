// Durability of the on-device log (store.cpp) against what flash storage does to it:
// power cut at any byte, writes that fail part way (full or failing flash), firmware
// updates reading old logs, and several tasks using one store.
//   ./build/test_durability -tc="*sweep*"
#include "metrics.h"
#include "store.h"
#include "test_support.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <string>
#include <stdlib.h>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>
#include <tuple>
#include <vector>

using test::read_file;
using test::TempDir;

static const char* HEADER = "#aquarium-hq log v1\n";
static Now clock_now(int64_t epoch, uint32_t boot = 1, uint32_t up = 100) { return {true, epoch, boot, up}; }
static Now no_clock(uint32_t boot, uint32_t up) { return {false, 0, boot, up}; }

static void write_file(const std::string& path, const std::string& data) {
  FILE* f = fopen(path.c_str(), "wb");
  REQUIRE(f);
  fwrite(data.data(), 1, data.size(), f);
  fclose(f);
}

static std::string seg_path(const std::string& dir, int n) {
  char name[32];
  snprintf(name, sizeof name, "/log/%08d.log", n);
  return dir + name;
}

// What an entry is, without its time (times depend on clock records that may be cut off).
struct Seen {
  uint32_t seg, line;
  char type;
  std::string what, ref;
  float value;
  bool operator==(const Seen& o) const {
    bool same_value = (value != value && o.value != o.value) || value == o.value;
    return std::tie(seg, line, type, what, ref) == std::tie(o.seg, o.line, o.type, o.what, o.ref) && same_value;
  }
};
namespace doctest {
template <> struct StringMaker<std::vector<Seen>> {
  static String convert(const std::vector<Seen>& v) {
    String out = "[";
    for (const Seen& s : v) {
      char b[160];
      snprintf(b, sizeof b, "%u.%u %c %s %g %s; ", (unsigned)s.seg, (unsigned)s.line, s.type, s.what.c_str(),
               (double)s.value, s.ref.c_str());
      out += b;
    }
    return out + "]";
  }
};
}  // namespace doctest

static std::vector<Seen> entries(const Store& s, bool include_voided = true) {
  std::vector<Seen> v;
  s.for_each([](const Entry& e, void* ctx) {
    auto* out = (std::vector<Seen>*)ctx;
    out->push_back({e.id.seg, e.id.line, e.type, e.type == 'R' ? metric_spec(e.metric).key : e.event_type,
                    e.client_ref, e.value});
    return true;
  }, &v, include_voided);
  return v;
}

// The running store agrees with a fresh one loaded from the same files: nothing it counted
// is missing on disk, nothing on disk is unknown to it.
static void check_same_as_reloaded(const Store& s, const std::string& dir, const Now& now) {
  Store fresh;
  REQUIRE(fresh.open(dir.c_str()));
  CHECK(fresh.stats().records == s.stats().records);
  CHECK(fresh.stats().voided == s.stats().voided);
  CHECK(entries(fresh) == entries(s));
  Snapshot a = {}, b = {};
  s.snapshot(now, &a);
  fresh.snapshot(now, &b);
  for (int m = 0; m < M_COUNT; m++) {
    CHECK_MESSAGE(a.m[m].valid == b.m[m].valid, metric_spec(m).key);
    if (a.m[m].valid && b.m[m].valid) CHECK_MESSAGE(a.m[m].value == b.m[m].value, metric_spec(m).key);
  }
  CHECK(a.water_change_age_s == b.water_change_age_s);
}

static ImportRow import_row(int metric, float value, int64_t epoch) {
  ImportRow r = {};
  r.type = 'R';
  r.metric = metric;
  r.value = value;
  r.epoch = epoch;
  snprintf(r.source_id, sizeof r.source_id, "csv");
  return r;
}

// A log with every kind of line: readings, care, a clockless boot dated by a T record,
// an import batch (one write of several lines) and a void.
static void write_known_log(const std::string& dir) {
  Store s;
  REQUIRE(s.open(dir.c_str()));
  REQUIRE(s.add_reading(clock_now(1000), M_PH, 7.0f, "manual", "phone", "p1") == AddStatus::Stored);
  REQUIRE(s.add_care(clock_now(1010), "water_change", 25, "c1") == AddStatus::Stored);
  REQUIRE(s.add_reading(no_clock(2, 5), M_TEMP, 78.5f, "sensor", "probe", nullptr) == AddStatus::Stored);
  REQUIRE(s.note_clock(clock_now(5000, 2, 60)) == AddStatus::Stored);
  std::vector<AddStatus> st;
  REQUIRE(s.import_rows({import_row(M_NO3, 10, 900), import_row(M_NO3, 15, 950), import_row(M_NH3, 0, 960)}, &st));
  EntryId wrong;
  REQUIRE(s.add_reading(clock_now(5100, 2, 160), M_PH, 8.4f, "manual", "phone", "p2", &wrong) == AddStatus::Stored);
  REQUIRE(s.void_entry(clock_now(5110, 2, 170), wrong) == AddStatus::Stored);
  REQUIRE(s.add_care(clock_now(5120, 2, 180), "feeding", NAN, "c2") == AddStatus::Stored);
}

// ---------------- power cut at every byte ----------------
TEST_CASE("durability: power-loss sweep over every byte of a segment") {
  TempDir src("aqhq-dur");
  write_known_log(src.path);
  const std::string full = read_file(seg_path(src.path, 1));
  REQUIRE(full.size() > 200);
  std::vector<Seen> all;
  {
    Store s;
    REQUIRE(s.open(src.path.c_str()));
    all = entries(s);
    REQUIRE(all.size() == 8);
  }

  for (size_t cut = 0; cut <= full.size(); cut++) {
    CAPTURE(cut);
    const std::string kept = full.substr(0, cut);
    uint32_t complete = 0;   // complete lines, header included (numbered 0 .. complete - 1)
    for (char c : kept) complete += c == '\n';
    const bool torn = !kept.empty() && kept.back() != '\n';
    const bool header_ok = kept.compare(0, strlen(HEADER), HEADER) == 0;
    std::vector<Seen> expected;
    if (header_ok)
      for (const Seen& e : all) if (e.line < complete) expected.push_back(e);

    TempDir d("aqhq-cut");
    REQUIRE(mkdir((d.path + "/log").c_str(), 0775) == 0);
    write_file(seg_path(d.path, 1), kept);

    Store s;
    REQUIRE(s.open(d.path.c_str()));                       // load_segment
    CHECK(s.stats().records == expected.size());
    CHECK(entries(s) == expected);                         // read_segment: same lines, same ids
    EntryId id;
    REQUIRE(s.add_reading(clock_now(9000, 3, 10), M_NO2, 0.25f, "manual", "phone", "after", &id) == AddStatus::Stored);
    if (header_ok) CHECK((id.seg == 1 && id.line == complete + (torn ? 1 : 0)));   // append_line: a torn line keeps its number
    else CHECK((id.seg == 2 && id.line == 1));             // a torn header: never append to it
    CHECK(read_file(seg_path(d.path, 1)).compare(0, kept.size(), kept) == 0);   // nothing rewritten

    expected.push_back({id.seg, id.line, 'R', "nitrite_ppm", "after", 0.25f});
    check_same_as_reloaded(s, d.path, clock_now(9100, 3, 110));
    Store again;
    REQUIRE(again.open(d.path.c_str()));
    CHECK(entries(again) == expected);
    if (header_ok && torn) CHECK(again.stats().skipped_lines == 1);
  }
}

// ---------------- writes that fail part way ----------------
// The flash takes g_budget more bytes, then nothing (a full or failing flash). g_lie: the
// bytes all land but the write reports failure (fsync or close failed afterwards).
static long g_budget = -1;
static bool g_lie = false;
static size_t limited_write(const void* data, size_t n, FILE* f) {
  if (g_lie) { fwrite(data, 1, n, f); return n - 1; }
  size_t take = g_budget < 0 ? n : (size_t)g_budget < n ? (size_t)g_budget : n;
  size_t put = fwrite(data, 1, take, f);
  if (g_budget >= 0) g_budget -= (long)put;
  return put;
}
struct FailingFlash {
  FailingFlash() { g_budget = -1; g_lie = false; Store::set_write_fn(limited_write); }
  ~FailingFlash() { g_budget = -1; g_lie = false; Store::set_write_fn(nullptr); }
};

static size_t count_ref(const Store& s, const char* ref) {
  size_t n = 0;
  for (const Seen& e : entries(s)) n += e.ref == ref;
  return n;
}

TEST_CASE("regression: a torn line came back after a restart as a different record (void of 1.12 as 1.1)") {
  TempDir d("aqhq-dur");
  {
    Store s;
    REQUIRE(s.open(d.path.c_str()));   // creates log/
  }
  // Twelve readings, then a power cut stopped "V,...,1.12\n" after "1.1". The next record used
  // to close it with a bare newline, which made "V,...,1.1" a whole line: the restart then
  // removed reading 1.1 instead of 1.12.
  std::string log = HEADER;
  for (int i = 1; i <= 12; i++)
    log += "R,176700" + std::to_string(1000 + i) + ",3," + std::to_string(i) + ",ph,7." + std::to_string(i % 10) +
           ",manual,phone,r" + std::to_string(i) + "\n";
  log += "V,1767002000,3,100,1.1";
  write_file(seg_path(d.path, 1), log);
  {
    Store s;
    REQUIRE(s.open(d.path.c_str()));
    CHECK(s.stats().voided == 0);
    REQUIRE(s.add_care(clock_now(1767002100, 4), "feeding", NAN, nullptr) == AddStatus::Stored);
  }
  Store s;
  REQUIRE(s.open(d.path.c_str()));
  CHECK(s.stats().voided == 0);           // the torn void stays skipped
  EntryId first = {1, 1};
  CHECK(!s.is_voided(first));
  CHECK(s.stats().records == 13);
}

TEST_CASE("durability: a reading cut off by a full flash is not counted; the retry stores it once") {
  FailingFlash flash;
  TempDir d("aqhq-dur");
  Store s;
  REQUIRE(s.open(d.path.c_str()));
  REQUIRE(s.add_reading(clock_now(1000), M_PH, 7.0f, "manual", "phone", "a") == AddStatus::Stored);
  g_budget = 12;   // half a line
  CHECK(s.add_reading(clock_now(1100), M_PH, 7.4f, "manual", "phone", "b") == AddStatus::IoError);
  Snapshot snap = {};
  s.snapshot(clock_now(1101), &snap);
  CHECK(!snap.storage_ok);
  CHECK(snap.m[M_PH].value == 7.0f);
  check_same_as_reloaded(s, d.path, clock_now(1102));

  g_budget = -1;   // space again
  EntryId id;
  CHECK(s.add_reading(clock_now(1200), M_PH, 7.4f, "manual", "phone", "b", &id) == AddStatus::Stored);
  CHECK((id.seg == 1 && id.line == 3));   // line 2 is the torn one
  CHECK(count_ref(s, "b") == 1);
  check_same_as_reloaded(s, d.path, clock_now(1201));
}

TEST_CASE("regression: a write that landed but reported failure was stored twice by the retry") {
  FailingFlash flash;
  TempDir d("aqhq-dur");
  Store s;
  REQUIRE(s.open(d.path.c_str()));
  REQUIRE(s.add_reading(clock_now(1000), M_PH, 7.0f, "manual", "phone", "a") == AddStatus::Stored);
  g_lie = true;
  CHECK(s.add_reading(clock_now(1100), M_PH, 7.4f, "manual", "phone", "b") == AddStatus::IoError);
  CHECK(s.add_care(clock_now(1110), "feeding", NAN, "f") == AddStatus::IoError);
  g_lie = false;
  // the phone retries both with the same client_ref
  AddStatus r = s.add_reading(clock_now(1200), M_PH, 7.4f, "manual", "phone", "b");
  AddStatus c = s.add_care(clock_now(1210), "feeding", NAN, "f");
  CHECK(((r == AddStatus::Stored || r == AddStatus::Duplicate) && (c == AddStatus::Stored || c == AddStatus::Duplicate)));
  CHECK(count_ref(s, "b") == 1);
  CHECK(count_ref(s, "f") == 1);
  check_same_as_reloaded(s, d.path, clock_now(1300));
}

TEST_CASE("durability: an import batch cut part way; importing it again stores each row once") {
  FailingFlash flash;
  TempDir d("aqhq-dur");
  Store s;
  REQUIRE(s.open(d.path.c_str()));
  REQUIRE(s.add_reading(clock_now(1000), M_PH, 7.0f, "manual", "phone", "a") == AddStatus::Stored);
  const std::vector<ImportRow> rows = {import_row(M_NO3, 10, 900), import_row(M_NO3, 15, 950), import_row(M_NH3, 0, 960)};
  std::vector<AddStatus> st;
  g_budget = 80;   // the first row's line and part of the second
  CHECK(!s.import_rows(rows, &st));
  check_same_as_reloaded(s, d.path, clock_now(1100));

  g_budget = -1;
  REQUIRE(s.import_rows(rows, &st));   // "importing the file again is safe"
  s.import_end();
  Store fresh;
  REQUIRE(fresh.open(d.path.c_str()));
  size_t no3 = 0, nh3 = 0;
  for (const Seen& e : entries(fresh)) { no3 += e.what == "nitrate_ppm"; nh3 += e.what == "ammonia_ppm"; }
  CHECK(no3 == 2);
  CHECK(nh3 == 1);
  check_same_as_reloaded(s, d.path, clock_now(1200));
}

TEST_CASE("durability: a void cut off is not applied; the retry applies it once") {
  FailingFlash flash;
  TempDir d("aqhq-dur");
  Store s;
  REQUIRE(s.open(d.path.c_str()));
  EntryId a, b;
  REQUIRE(s.add_reading(clock_now(1000), M_PH, 7.0f, "manual", "phone", "a", &a) == AddStatus::Stored);
  REQUIRE(s.add_reading(clock_now(1010), M_PH, 8.4f, "manual", "phone", "b", &b) == AddStatus::Stored);
  g_budget = 5;
  CHECK(s.void_entry(clock_now(1020), b) == AddStatus::IoError);
  CHECK(!s.is_voided(b));
  check_same_as_reloaded(s, d.path, clock_now(1030));
  g_budget = -1;
  CHECK(s.void_entry(clock_now(1040), b) == AddStatus::Stored);
  CHECK(s.void_entry(clock_now(1050), b) == AddStatus::Duplicate);
  Snapshot snap = {};
  s.snapshot(clock_now(1060), &snap);
  CHECK(snap.m[M_PH].value == 7.0f);
  check_same_as_reloaded(s, d.path, clock_now(1060));
}

TEST_CASE("durability: a new segment whose header is cut off is never appended to") {
  FailingFlash flash;
  TempDir d("aqhq-dur");
  Store s;
  REQUIRE(s.open(d.path.c_str()));
  g_budget = 7;   // "#aquari"
  CHECK(s.add_reading(clock_now(1000), M_PH, 7.0f, "manual", "phone", "a") == AddStatus::IoError);
  g_budget = -1;
  EntryId id;
  CHECK(s.add_reading(clock_now(1100), M_PH, 7.0f, "manual", "phone", "a", &id) == AddStatus::Stored);
  CHECK(id.seg == 2);
  CHECK(read_file(seg_path(d.path, 1)) == "#aquari");
  check_same_as_reloaded(s, d.path, clock_now(1200));
}

TEST_CASE("durability: a write stopped at every byte, then space again: memory always matches the files") {
  // Where a full flash stops one write (a reading, a care event, an import batch or a
  // void), at every byte; then one more save, and the store must match a reload.
  FailingFlash flash;
  for (int kind = 0; kind < 4; kind++) {
    for (long budget = 0; budget < 140; budget++) {
      CAPTURE(kind);
      CAPTURE(budget);
      TempDir d("aqhq-budget");
      Store s;
      REQUIRE(s.open(d.path.c_str()));
      EntryId first;
      REQUIRE(s.add_reading(clock_now(1000), M_PH, 7.0f, "manual", "phone", "a", &first) == AddStatus::Stored);
      g_budget = budget;
      std::vector<AddStatus> st;
      switch (kind) {
        case 0: s.add_reading(clock_now(1100), M_TEMP, 78.5f, "sensor", "probe", "t"); break;
        case 1: s.add_care(clock_now(1100), "water_change", 30, "w"); break;
        case 2: s.import_rows({import_row(M_NO3, 10, 900), import_row(M_NO3, 15, 950)}, &st); break;
        case 3: s.void_entry(clock_now(1100), first); break;
      }
      g_budget = -1;
      check_same_as_reloaded(s, d.path, clock_now(1200));
      REQUIRE(s.add_reading(clock_now(1300), M_NO2, 0, "manual", "phone", "z") == AddStatus::Stored);
      check_same_as_reloaded(s, d.path, clock_now(1400));
    }
  }
}

// ---------------- old logs, new firmware ----------------
// fixtures/logs/<name> copied to a temp folder (the store may append to it).
static void copy_fixture(const char* name, const std::string& to) {
  std::string cmd = std::string("cp -R '") + FIXTURES_DIR + "/logs/" + name + "/log' '" + to + "/log'";
  REQUIRE(system(cmd.c_str()) == 0);
}

TEST_CASE("durability: format v1 fixture (every record type) loads the same in this firmware") {
  TempDir d("aqhq-fixture");
  copy_fixture("v1-all-records", d.path);
  const std::string seg1 = read_file(seg_path(d.path, 1));
  Store s;
  REQUIRE(s.open(d.path.c_str()));
  Store::Stats st = s.stats();
  CHECK(st.records == 11);
  CHECK(st.voided == 1);
  CHECK(st.segments == 2);
  CHECK(st.skipped_segments == 0);
  CHECK(st.skipped_lines == 3);   // X (newer firmware), the closed-off torn line, the torn end
  CHECK(st.bytes == 707);

  const float NO = NAN;
  CHECK(entries(s, false) == std::vector<Seen>{
    {1, 1, 'R', "temperature_f", "", 78.4f}, {1, 2, 'R', "ph", "m3k9x2-7f", 7.2f},
    {1, 3, 'C', "water_change", "m3k9x2-80", 25}, {1, 4, 'C', "feeding", "", NO},
    {1, 5, 'R', "ammonia_ppm", "", 0.25f}, {1, 7, 'R', "nitrite_ppm", "", 0},
    {1, 8, 'R', "nitrate_ppm", "csv:00000000000000aa", 10}, {1, 9, 'C', "water_change", "csv:00000000000000bb", 30},
    {2, 1, 'R', "ph", "m3k9x2-99", 6.9f}, {2, 2, 'C', "medication", "med-1", NO}});
  CHECK(entries(s, true).size() == 11);
  CHECK(s.is_voided({1, 10}));

  // times: a clockless boot dated by its T record; a boot never dated stays at 0
  std::vector<std::pair<std::string, int64_t>> times;
  s.for_each([](const Entry& e, void* ctx) {
    char id[24];
    entry_id_format(e.id, id, sizeof id);
    ((std::vector<std::pair<std::string, int64_t>>*)ctx)->push_back({id, e.epoch});
    return true;
  }, &times);
  CHECK(times[4] == std::make_pair(std::string("1.5"), (int64_t)(1767100000 - 120 + 30)));
  CHECK(times[5] == std::make_pair(std::string("1.7"), (int64_t)0));

  // what the screen and phone show
  const Now now = clock_now(1767400000, 16, 100);
  Snapshot snap = {};
  s.snapshot(now, &snap);
  CHECK(snap.storage_ok);
  CHECK(snap.have_data);
  CHECK(snap.m[M_TEMP].value == 78.4f);
  CHECK(std::string(snap.m[M_TEMP].source) == "sensor");
  CHECK(snap.m[M_PH].value == 6.9f);                    // 8.6 was voided; the torn 7.1 never counts
  CHECK(std::string(snap.m[M_PH].status) == "ok");
  CHECK(snap.m[M_NH3].value == 0.25f);
  CHECK(std::string(snap.m[M_NH3].status) == "warning");
  CHECK((snap.m[M_NH3].age_known && snap.m[M_NH3].age_s == 1767400000u - 1767099910u));
  CHECK((snap.m[M_NO2].valid && !snap.m[M_NO2].age_known));
  CHECK(std::string(snap.m[M_NO3].source) == "import");
  CHECK(snap.water_change_age_s == 1767400000 - 1767000200);   // the older import doesn't replace it
  CHECK(snap.feeding_age_s == 1767400000 - 1767000300);

  static Trend t;
  s.trend(now, M_PH, 365 * 86400, &t);
  CHECK((t.readings == 2 && t.latest == 6.9f && t.min == 6.9f && t.max == 7.2f));
  s.trend(now, M_NO2, 365 * 86400, &t);
  CHECK((t.readings == 0 && t.undated == 1));
  std::vector<Entry> recent;
  s.recent('R', -1, 50, &recent);
  REQUIRE(recent.size() == 6);
  CHECK((recent[0].id.seg == 2 && recent[0].id.line == 1));

  // retries, imports and undo still know the old entries
  CHECK(s.add_reading(now, M_PH, 7.2f, "manual", "phone", "m3k9x2-7f") == AddStatus::Duplicate);
  CHECK(s.add_reading(now, M_PH, 6.9f, "manual", "phone", "m3k9x2-99") == AddStatus::Duplicate);
  CHECK(s.add_care(now, "medication", NAN, "med-1") == AddStatus::Duplicate);
  std::vector<AddStatus> imp;
  REQUIRE(s.import_rows({import_row(M_NO3, 10, 1766900000), import_row(M_PH, 7.2f, 1767000100), import_row(M_PH, 8.6f, 1767200000)}, &imp));
  CHECK(imp == std::vector<AddStatus>{AddStatus::Duplicate, AddStatus::Duplicate, AddStatus::Duplicate});
  s.import_end();
  CHECK(s.void_entry(now, {1, 10}) == AddStatus::Duplicate);
  CHECK(s.void_entry(now, {1, 6}) == AddStatus::Invalid);    // a clock record
  CHECK(s.void_entry(now, {1, 12}) == AddStatus::Invalid);   // the unknown record
  CHECK(s.void_entry(now, {1, 13}) == AddStatus::Invalid);   // the torn line

  // the next record goes after segment 2's torn end, which is closed off
  EntryId id;
  REQUIRE(s.add_reading(now, M_NO3, 15, "manual", "phone", "new", &id) == AddStatus::Stored);
  CHECK((id.seg == 2 && id.line == 4));
  CHECK(read_file(seg_path(d.path, 2)).find("\nR,1767300200,15,22,torn,,,,,,,,\nR,1767400000,") != std::string::npos);
  CHECK(read_file(seg_path(d.path, 1)) == seg1);             // old segments are never touched
  check_same_as_reloaded(s, d.path, now);
}

// ---------------- lifecycle ----------------
static std::string all_segments(const std::string& dir) {
  std::string out;
  for (int n = 1; n < 10; n++) out += read_file(seg_path(dir, n)) + "|";
  return out;
}

TEST_CASE("durability: every operation only appends, over several boots; ids survive restarts") {
  TempDir d("aqhq-dur");
  std::vector<Seen> before;
  std::string files;
  auto appended = [&](const char* what) {
    CAPTURE(what);
    std::string now_files = all_segments(d.path);
    // each segment's old bytes are still its first bytes
    size_t a = 0, b = 0;
    while (a < files.size()) {
      size_t ea = files.find('|', a), eb = now_files.find('|', b);
      CHECK(now_files.compare(b, ea - a, files, a, ea - a) == 0);
      a = ea + 1;
      b = eb + 1;
    }
    files = now_files;
  };
  EntryId ph, wc;
  for (uint32_t boot = 1; boot <= 3; boot++) {
    Store s;
    REQUIRE(s.open(d.path.c_str()));
    CHECK(entries(s) == before);                              // same entries, same ids, after the restart
    const int64_t T = 1767000000 + boot * 10000;
    REQUIRE(s.add_reading(no_clock(boot, 5), M_PH, 7.0f + boot / 10.0f, "manual", "screen", nullptr, &ph) == AddStatus::Stored);
    appended("clockless reading");
    REQUIRE(s.note_clock(clock_now(T, boot, 30)) == AddStatus::Stored);
    appended("clock record");
    REQUIRE(s.add_care(clock_now(T + 10, boot, 40), "water_change", 20, nullptr, &wc) == AddStatus::Stored);
    appended("care");
    std::vector<AddStatus> st;
    REQUIRE(s.import_rows({import_row(M_NO3, 5.0f * boot, T - 86400)}, &st));
    appended("import");
    REQUIRE(s.void_entry(clock_now(T + 20, boot, 50), ph) == AddStatus::Stored);
    appended("void");
    before = entries(s);
  }
  Store last;
  REQUIRE(last.open(d.path.c_str()));
  CHECK(entries(last) == before);
  CHECK(last.stats().voided == 3);
}

TEST_CASE("durability: one clock record per boot, also after a failed write reloads the log") {
  FailingFlash flash;
  TempDir d("aqhq-dur");
  Store s;
  REQUIRE(s.open(d.path.c_str()));
  REQUIRE(s.note_clock(clock_now(5000, 4, 60)) == AddStatus::Stored);
  g_lie = true;   // lands, reports failure: the store reloads the log
  CHECK(s.add_reading(clock_now(5010, 4, 70), M_PH, 7.0f, "manual", "phone", "r") == AddStatus::IoError);
  g_lie = false;
  CHECK(s.note_clock(clock_now(5020, 4, 80)) == AddStatus::Duplicate);
  CHECK(s.add_reading(clock_now(5030, 4, 90), M_PH, 7.0f, "manual", "phone", "r") == AddStatus::Duplicate);
  Snapshot snap = {};
  s.snapshot(clock_now(5040, 4, 100), &snap);
  CHECK(!snap.storage_ok);                                     // the failure still shows
  CHECK(s.add_reading(clock_now(5050, 4, 110), M_PH, 7.1f, "manual", "phone", "r2") == AddStatus::Stored);
  s.snapshot(clock_now(5060, 4, 120), &snap);
  CHECK(snap.storage_ok);                                      // until a write works again
  size_t clocks = 0;
  for (size_t p = 0; (p = read_file(seg_path(d.path, 1)).find("\nT,", p)) != std::string::npos; p++) clocks++;
  CHECK(clocks == 1);
}

// ---------------- several tasks, one store ----------------
// On the board the web task (core 0) and the data task share the store behind
// local_lock(); here threads do the same behind a mutex. ASan checks the memory; TSan
// runs it nightly (testing plan, step 13).
TEST_CASE("durability: saves, undos, imports and reads from several threads") {
  TempDir d("aqhq-threads");
  Store s;
  REQUIRE(s.open(d.path.c_str()));
  std::mutex lock;
  const int WRITERS = 4, EACH = 25;
  std::vector<EntryId> stored;
  std::atomic<bool> done(false);
  std::atomic<int> bad_values(0), out_of_order(0);
  uint32_t clock_s = 0;   // one device clock, moving on with each save (guarded by lock)

  std::vector<std::thread> threads;
  for (int w = 0; w < WRITERS; w++)
    threads.emplace_back([&, w] {
      for (int i = 0; i < EACH; i++) {
        char ref[24];
        snprintf(ref, sizeof ref, "w%d-%d", w, i);
        EntryId id;
        std::lock_guard<std::mutex> g(lock);
        clock_s++;
        Now now = clock_now(2000 + clock_s, 1, clock_s);
        AddStatus st = i % 5 == 4 ? s.add_care(now, "feeding", NAN, ref, &id)
                                  : s.add_reading(now, M_PH, 6.5f + (i % 10) / 10.0f, "manual", "phone", ref, &id);
        if (st == AddStatus::Stored) stored.push_back(id);
        if (i % 8 == 7 && !stored.empty()) s.void_entry(now, stored[stored.size() / 2]);
      }
    });
  threads.emplace_back([&] {   // the phone importing a CSV meanwhile
    for (int i = 0; i < 10; i++) {
      std::vector<AddStatus> st;
      std::lock_guard<std::mutex> g(lock);
      s.import_rows({import_row(M_NO3, 10 + i, 1000 + i), import_row(M_NH3, 0, 1000 + i)}, &st);
    }
  });
  for (int r = 0; r < 2; r++)
    threads.emplace_back([&] {   // the screen and phone reading
      while (!done) {
        std::lock_guard<std::mutex> g(lock);
        Snapshot snap = {};
        s.snapshot(clock_now(9000), &snap);
        if (snap.m[M_PH].valid && (snap.m[M_PH].value < 6.5f || snap.m[M_PH].value > 7.41f)) bad_values++;
        std::vector<Entry> v;
        s.recent('R', M_PH, 20, &v);
        for (size_t i = 1; i < v.size(); i++) if (v[i].epoch > v[i - 1].epoch) out_of_order++;   // newest first
      }
    });
  for (int i = 0; i < WRITERS + 1; i++) threads[i].join();
  done = true;
  for (size_t i = WRITERS + 1; i < threads.size(); i++) threads[i].join();

  CHECK(bad_values == 0);
  CHECK(out_of_order == 0);
  CHECK(stored.size() == (size_t)(WRITERS * EACH));
  std::vector<Seen> all = entries(s);
  CHECK(all.size() == (size_t)(WRITERS * EACH + 20));
  std::vector<uint64_t> ids;
  for (const Seen& e : all) ids.push_back(((uint64_t)e.seg << 32) | e.line);
  std::sort(ids.begin(), ids.end());
  CHECK(std::adjacent_find(ids.begin(), ids.end()) == ids.end());   // every entry has its own id
  check_same_as_reloaded(s, d.path, clock_now(9100));
}
