// Unit tests for metrics.cpp (thresholds) and store.cpp (the on-device log).
// Each test uses a fresh temp directory, standing in for the board's /littlefs.
#include "metrics.h"
#include "store.h"
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include <unistd.h>

static int g_fail = 0, g_checks = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { g_fail++; \
  printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_NEAR(a, b) CHECK(fabs((double)(a) - (double)(b)) < 1e-4)

static std::string temp_dir() {
  char tmpl[] = "/tmp/aqhq-store-XXXXXX";
  char* d = mkdtemp(tmpl);
  return d ? d : "";
}

static void rm_rf(const std::string& dir) {
  std::string cmd = "rm -rf '" + dir + "'";
  if (system(cmd.c_str()) != 0) printf("warning: could not remove %s\n", dir.c_str());
}

static std::string read_file(const std::string& path) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return "";
  std::string s;
  char buf[512];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
  fclose(f);
  return s;
}

static void write_file(const std::string& path, const std::string& data, const char* mode = "wb") {
  FILE* f = fopen(path.c_str(), mode);
  fwrite(data.data(), 1, data.size(), f);
  fclose(f);
}

static int count_segments(const std::string& dir) {
  DIR* d = opendir((dir + "/log").c_str());
  int n = 0;
  while (dirent* e = readdir(d)) if (strstr(e->d_name, ".log")) n++;
  closedir(d);
  return n;
}

static Now clock_now(int64_t epoch, uint32_t boot = 1, uint32_t up = 100) { return {true, epoch, boot, up}; }
static Now no_clock(uint32_t boot, uint32_t up) { return {false, 0, boot, up}; }
static const float NO_AMOUNT = NAN;

// ---------------- metrics ----------------
static void test_metrics() {
  CHECK(metric_from_key("ph") == M_PH);
  CHECK(metric_from_key("tds_ppm") == -1);
  CHECK(metric_from_key(nullptr) == -1);
  CHECK(!strcmp(metric_spec(M_TEMP).unit, "°F"));
  // boundaries are inclusive, like the old backend
  CHECK(metric_level(M_TEMP, 76) == L_OK && metric_level(M_TEMP, 82) == L_OK);
  CHECK(metric_level(M_TEMP, 75.9f) == L_WARNING && metric_level(M_TEMP, 72) == L_WARNING);
  CHECK(metric_level(M_TEMP, 71.9f) == L_ALERT && metric_level(M_TEMP, 86.1f) == L_ALERT);
  CHECK(metric_level(M_NH3, 0) == L_OK);
  CHECK(metric_level(M_NH3, 0.25f) == L_WARNING);   // any detectable ammonia is not ok
  CHECK(metric_level(M_NH3, 0.5f) == L_ALERT);
  CHECK(metric_level(M_NO3, 20) == L_OK && metric_level(M_NO3, 40) == L_WARNING &&
        metric_level(M_NO3, 41) == L_ALERT);
  CHECK(metric_plausible(M_PH, 14) && !metric_plausible(M_PH, 14.1f) && !metric_plausible(M_PH, -1));
  CHECK(!metric_plausible(M_TEMP, NAN));
  CHECK(!strcmp(level_name(L_WARNING), "warning"));
}

// ---------------- store ----------------
static void test_empty_store() {
  std::string d = temp_dir();
  Store s;
  CHECK(s.open(d.c_str()));
  Snapshot snap = {};
  s.snapshot(clock_now(1000), &snap);
  CHECK(!snap.have_data && snap.storage_ok);
  for (int i = 0; i < M_COUNT; i++) CHECK(!snap.m[i].valid);
  CHECK(snap.water_change_age_s == -1 && snap.feeding_age_s == -1);
  CHECK(count_segments(d) == 0);   // nothing written until the first record
  rm_rf(d);
}

static void test_add_and_snapshot() {
  std::string d = temp_dir();
  Store s;
  s.open(d.c_str());
  CHECK(s.add_reading(clock_now(1000), M_TEMP, 79.2f, "manual", "screen", "r1") == AddStatus::Stored);
  CHECK(s.add_reading(clock_now(1100), M_NO3, 30, "manual", "screen", nullptr) == AddStatus::Stored);
  CHECK(s.add_care(clock_now(1200), "water_change", 25, "c1") == AddStatus::Stored);
  CHECK(s.add_care(clock_now(1300), "feeding", NO_AMOUNT, nullptr) == AddStatus::Stored);
  Snapshot snap = {};
  s.snapshot(clock_now(1500), &snap);
  CHECK(snap.have_data && snap.storage_ok);
  CHECK(snap.m[M_TEMP].valid);
  CHECK_NEAR(snap.m[M_TEMP].value, 79.2);
  CHECK(!strcmp(snap.m[M_TEMP].status, "ok"));
  CHECK(!strcmp(snap.m[M_TEMP].source, "manual"));
  CHECK(snap.m[M_TEMP].age_known && snap.m[M_TEMP].age_s == 500);
  CHECK(!strcmp(snap.m[M_NO3].status, "warning"));
  CHECK(!snap.m[M_PH].valid);
  CHECK(snap.water_change_age_known && snap.water_change_age_s == 300);   // feeding doesn't count
  CHECK(snap.feeding_age_known && snap.feeding_age_s == 200);
  // the newest reading for a metric wins
  s.add_reading(clock_now(1600), M_TEMP, 88, "sensor", "probe1", nullptr);
  s.snapshot(clock_now(1600), &snap);
  CHECK_NEAR(snap.m[M_TEMP].value, 88);
  CHECK(!strcmp(snap.m[M_TEMP].status, "alert"));
  CHECK(s.stats().records == 5 && s.stats().segments == 1);
  rm_rf(d);
}

static void test_survives_restart() {
  std::string d = temp_dir();
  {
    Store s;
    s.open(d.c_str());
    s.add_reading(clock_now(1000), M_PH, 7.1f, "manual", "screen", "r1");
    s.add_care(clock_now(1000), "water_change", 50, nullptr);
    s.add_care(clock_now(2000), "feeding", NO_AMOUNT, nullptr);
    s.add_care(clock_now(2100), "medication", NO_AMOUNT, nullptr);   // not a feeding
  }
  Store s2;
  CHECK(s2.open(d.c_str()));
  Snapshot snap = {};
  s2.snapshot(clock_now(4600, 2, 5), &snap);   // later boot, clock set
  CHECK(snap.m[M_PH].valid);
  CHECK_NEAR(snap.m[M_PH].value, 7.1);
  CHECK(snap.m[M_PH].age_known && snap.m[M_PH].age_s == 3600);
  CHECK(snap.water_change_age_s == 3600);
  CHECK(snap.feeding_age_known && snap.feeding_age_s == 2600);
  CHECK(s2.stats().records == 4);
  // client_refs remembered from the log, so a retry after a reboot is still a no-op
  CHECK(s2.add_reading(clock_now(4700, 2, 6), M_PH, 7.1f, "manual", "screen", "r1") == AddStatus::Duplicate);
  rm_rf(d);
}

static void test_ages_without_clock() {
  std::string d = temp_dir();
  Store s;
  s.open(d.c_str());
  s.add_reading(no_clock(7, 100), M_NH3, 0, "manual", "screen", nullptr);
  Snapshot snap = {};
  s.snapshot(no_clock(7, 160), &snap);                 // same boot: uptime gives the age
  CHECK(snap.m[M_NH3].age_known && snap.m[M_NH3].age_s == 60);
  s.snapshot(no_clock(8, 10), &snap);                  // after a restart, no clock: unknown
  CHECK(snap.m[M_NH3].valid && !snap.m[M_NH3].age_known);
  s.snapshot(clock_now(999999, 8, 10), &snap);         // clock now set, but the record has none
  CHECK(!snap.m[M_NH3].age_known);
  CHECK(read_file(d + "/log/00000001.log").find("R,0,7,100,ammonia_ppm,0,manual,screen,\n") != std::string::npos);
  rm_rf(d);
}

static void test_file_format() {
  std::string d = temp_dir();
  Store s;
  s.open(d.c_str());
  s.add_reading(clock_now(1733300000), M_PH, 6.9f, "manual", "screen", "a1b2-3");
  s.add_care(clock_now(1733300100, 1, 200), "water_change", 25, "a1b2-4");
  std::string f = read_file(d + "/log/00000001.log");
  CHECK(f == "#aquarium-hq log v1\n"
             "R,1733300000,1,100,ph,6.9,manual,screen,a1b2-3\n"
             "C,1733300100,1,200,water_change,25,a1b2-4\n");
  rm_rf(d);
}

static void test_client_ref() {
  std::string d = temp_dir();
  Store s;
  s.open(d.c_str());
  CHECK(s.add_reading(clock_now(1), M_PH, 7, "manual", "phone", "x1") == AddStatus::Stored);
  CHECK(s.add_reading(clock_now(2), M_PH, 7, "manual", "phone", "x1") == AddStatus::Duplicate);
  CHECK(s.add_reading(clock_now(3), M_PH, 7, "manual", "screen", "x1") == AddStatus::Stored);  // other device
  CHECK(s.add_reading(clock_now(4), M_PH, 7, "manual", "phone", "x2") == AddStatus::Stored);
  CHECK(s.add_reading(clock_now(5), M_PH, 7, "manual", "phone", "") == AddStatus::Stored);
  CHECK(s.add_reading(clock_now(6), M_PH, 7, "manual", "phone", "") == AddStatus::Stored);    // no ref: no dedupe
  CHECK(s.add_care(clock_now(7), "water_change", 25, "x1") == AddStatus::Stored);  // care refs separate
  CHECK(s.add_care(clock_now(8), "water_change", 25, "x1") == AddStatus::Duplicate);
  CHECK(s.stats().records == 6);
  rm_rf(d);
}

static void test_validation() {
  std::string d = temp_dir();
  Store s;
  s.open(d.c_str());
  CHECK(s.add_reading(clock_now(1), M_PH, 15, "manual", "screen", nullptr) == AddStatus::Invalid);
  CHECK(s.add_reading(clock_now(1), M_PH, NAN, "manual", "screen", nullptr) == AddStatus::Invalid);
  CHECK(s.add_reading(clock_now(1), -1, 7, "manual", "screen", nullptr) == AddStatus::Invalid);
  CHECK(s.add_reading(clock_now(1), M_COUNT, 7, "manual", "screen", nullptr) == AddStatus::Invalid);
  CHECK(s.add_reading(clock_now(1), M_PH, 7, "guess", "screen", nullptr) == AddStatus::Invalid);
  CHECK(s.add_reading(clock_now(1), M_PH, 7, "manual", "", nullptr) == AddStatus::Invalid);
  CHECK(s.add_reading(clock_now(1), M_PH, 7, "manual", "has,comma", nullptr) == AddStatus::Invalid);
  CHECK(s.add_reading(clock_now(1), M_PH, 7, "manual", "screen", "new\nline") == AddStatus::Invalid);
  CHECK(s.add_reading(clock_now(1), M_PH, 7, "manual", std::string(41, 'a').c_str(), nullptr) == AddStatus::Invalid);
  CHECK(s.add_care(clock_now(1), "party", NO_AMOUNT, nullptr) == AddStatus::Invalid);
  CHECK(s.add_care(clock_now(1), "water_change", 150, nullptr) == AddStatus::Invalid);
  CHECK(s.add_care(clock_now(1), "water_change", -1, nullptr) == AddStatus::Invalid);
  CHECK(s.stats().records == 0 && count_segments(d) == 0);
  Store closed;
  CHECK(closed.add_reading(clock_now(1), M_PH, 7, "manual", "screen", nullptr) == AddStatus::IoError);
  rm_rf(d);
}

static void test_torn_last_line() {
  std::string d = temp_dir();
  {
    Store s;
    s.open(d.c_str());
    s.add_reading(clock_now(1000), M_PH, 7.0f, "manual", "screen", nullptr);
  }
  // power cut halfway through the next record
  write_file(d + "/log/00000001.log", "R,1100,1,200,ph,6.", "ab");
  Store s2;
  CHECK(s2.open(d.c_str()));
  CHECK(s2.stats().records == 1 && s2.stats().skipped_lines == 1);
  Snapshot snap = {};
  s2.snapshot(clock_now(1200), &snap);
  CHECK_NEAR(snap.m[M_PH].value, 7.0);           // the torn reading is ignored
  CHECK(s2.add_reading(clock_now(1300), M_PH, 7.2f, "manual", "screen", nullptr) == AddStatus::Stored);
  Store s3;
  s3.open(d.c_str());                              // the new record starts on its own line
  s3.snapshot(clock_now(1400), &snap);
  CHECK_NEAR(snap.m[M_PH].value, 7.2);
  CHECK(s3.stats().records == 2 && s3.stats().skipped_lines == 1);
  rm_rf(d);
}

static void test_unknown_lines_and_versions() {
  std::string d = temp_dir();
  std::string log = d + "/log";
  Store tmp;
  tmp.open(d.c_str());   // creates the folders
  write_file(log + "/00000001.log",
             "#aquarium-hq log v1\n"
             "R,1000,1,1,ph,7,manual,screen,\n"
             "X,something,from,a,newer,version\n"
             "R,1001,1,2,tds_ppm,250,sensor,probe,\n"     // metric this firmware doesn't know
             "R,1002,1,3,ph\n"                              // too few fields
             "\n");
  write_file(log + "/00000002.log", "#aquarium-hq log v2\nZ,new,stuff\n");
  Store s;
  CHECK(s.open(d.c_str()));
  CHECK(s.stats().records == 1);
  CHECK(s.stats().skipped_lines == 4);
  CHECK(s.stats().segments == 1 && s.stats().skipped_segments == 1);
  // never appends to a segment in a format it doesn't understand
  CHECK(s.add_reading(clock_now(2000), M_PH, 7.4f, "manual", "screen", nullptr) == AddStatus::Stored);
  CHECK(read_file(log + "/00000002.log") == "#aquarium-hq log v2\nZ,new,stuff\n");
  CHECK(read_file(log + "/00000003.log").find("#aquarium-hq log v1\nR,2000,") == 0);
  rm_rf(d);
}

static void test_segment_rollover() {
  std::string d = temp_dir();
  Store s;
  s.open(d.c_str());
  // ~45 bytes a line: 6000 records is about 270 KB, past one 256 KB segment
  for (int i = 0; i < 6000; i++)
    CHECK(s.add_reading(clock_now(1000 + i), M_TEMP, 78 + (i % 10) * 0.1f, "sensor", "probe1", nullptr) == AddStatus::Stored);
  CHECK(count_segments(d) == 2);
  FILE* f = fopen((d + "/log/00000001.log").c_str(), "rb");
  fseek(f, 0, SEEK_END);
  long size1 = ftell(f);
  fclose(f);
  CHECK(size1 <= (long)Store::SEGMENT_BYTES);
  CHECK(read_file(d + "/log/00000002.log").find("#aquarium-hq log v1\n") == 0);
  Store s2;
  s2.open(d.c_str());
  CHECK(s2.stats().records == 6000 && s2.stats().segments == 2 && s2.stats().skipped_lines == 0);
  Snapshot snap = {};
  s2.snapshot(clock_now(7000), &snap);
  CHECK_NEAR(snap.m[M_TEMP].value, 78.9);   // record 5999
  rm_rf(d);
}

static void test_write_failure() {
  std::string d = temp_dir();
  Store s;
  s.open(d.c_str());
  CHECK(s.add_reading(clock_now(1), M_PH, 7, "manual", "screen", nullptr) == AddStatus::Stored);
  // make the log folder unwritable to simulate a failing flash
  std::string chmod = "chmod 500 '" + d + "/log' '" + d + "/log/00000001.log'";
  CHECK(system(chmod.c_str()) == 0);
  if (geteuid() == 0) { printf("skip write-failure checks (running as root)\n"); }
  else {
    CHECK(s.add_reading(clock_now(2), M_PH, 7.2f, "manual", "screen", "w1") == AddStatus::IoError);
    Snapshot snap = {};
    s.snapshot(clock_now(3), &snap);
    CHECK(!snap.storage_ok);
    CHECK_NEAR(snap.m[M_PH].value, 7.0);   // failed write didn't change the screen
    CHECK(system(("chmod 700 '" + d + "/log' '" + d + "/log/00000001.log'").c_str()) == 0);
    // retry with the same ref works once storage is back (the failed one wasn't remembered)
    CHECK(s.add_reading(clock_now(4), M_PH, 7.2f, "manual", "screen", "w1") == AddStatus::Stored);
    s.snapshot(clock_now(5), &snap);
    CHECK(snap.storage_ok);
  }
  system(("chmod -R 700 '" + d + "'").c_str());
  rm_rf(d);
}

static void test_open_failure() {
  Store s;
  CHECK(!s.open("/nonexistent-dir-for-aqhq/sub"));
  CHECK(!s.is_open());
  Snapshot snap = {};
  s.snapshot(clock_now(1), &snap);
  CHECK(!snap.storage_ok && !snap.have_data);
}

static void test_clock_correction() {
  std::string d = temp_dir();
  std::string seg = d + "/log/00000001.log";
  {
    Store s;
    s.open(d.c_str());
    // boot 7 starts without a clock
    s.add_reading(no_clock(7, 100), M_NH3, 0, "manual", "screen", nullptr);
    s.add_care(no_clock(7, 120), "water_change", 25, nullptr);
    s.add_care(no_clock(7, 130), "feeding", NO_AMOUNT, nullptr);
    CHECK(s.note_clock(no_clock(7, 150)) == AddStatus::Invalid);
    Snapshot snap = {};
    s.snapshot(no_clock(7, 160), &snap);
    CHECK(!snap.clock_ok && snap.now_epoch == 0);
    CHECK(snap.m[M_NH3].age_known && snap.m[M_NH3].age_s == 60);

    // NTP sets the clock 200 s into the boot: the boot began at 1733300000 - 200
    CHECK(s.note_clock(clock_now(1733300000, 7, 200)) == AddStatus::Stored);
    CHECK(s.note_clock(clock_now(1733300500, 7, 700)) == AddStatus::Duplicate);
    CHECK(s.stats().records == 3);
    std::string f = read_file(seg);
    CHECK(f.find("T,1733300000,7,200\n") != std::string::npos);
    CHECK(f.find("T,1733300500") == std::string::npos);
    // the log itself is never rewritten: the old lines keep epoch 0
    CHECK(f.find("R,0,7,100,ammonia_ppm,0,manual,screen,\n") != std::string::npos);

    s.snapshot(clock_now(1733300060, 7, 260), &snap);
    CHECK(snap.clock_ok && snap.now_epoch == 1733300060);
    CHECK(snap.m[M_NH3].age_known && snap.m[M_NH3].age_s == 160);
    CHECK(snap.water_change_age_known && snap.water_change_age_s == 140);
    CHECK(snap.feeding_age_known && snap.feeding_age_s == 130);

    // boot 9: saved without a clock, and the clock never got set in that boot
    s.add_reading(no_clock(9, 50), M_PH, 7.2f, "manual", "screen", nullptr);
  }
  // after a restart the boot 7 records are still dated; boot 9's stay unknown
  Store s;
  CHECK(s.open(d.c_str()));
  CHECK(s.stats().records == 4 && s.stats().skipped_lines == 0);
  Snapshot snap = {};
  s.snapshot(clock_now(1733400000, 10, 10), &snap);
  CHECK(snap.m[M_NH3].age_known && snap.m[M_NH3].age_s == 1733400000 - (1733299800 + 100));
  CHECK(snap.water_change_age_known && snap.water_change_age_s == 1733400000 - (1733299800 + 120));
  CHECK(snap.feeding_age_known && snap.feeding_age_s == 1733400000 - (1733299800 + 130));
  CHECK(snap.m[M_PH].valid && !snap.m[M_PH].age_known);
  rm_rf(d);

  // a clock line before the records it dates also works; malformed ones are skipped
  d = temp_dir();
  Store tmp;
  tmp.open(d.c_str());
  write_file(d + "/log/00000001.log",
             "#aquarium-hq log v1\n"
             "T,5000,3,100\n"
             "R,0,3,150,ph,7,manual,screen,\n"
             "T,0,4,5\n"                       // no real time
             "T,6000,4\n"                      // too few fields
             "R,0,4,20,nitrate_ppm,10,manual,screen,\n");
  Store s2;
  CHECK(s2.open(d.c_str()));
  CHECK(s2.stats().records == 2 && s2.stats().skipped_lines == 2);
  s2.snapshot(clock_now(5060, 11, 1), &snap);
  CHECK(snap.m[M_PH].age_known && snap.m[M_PH].age_s == 10);
  CHECK(snap.m[M_NO3].valid && !snap.m[M_NO3].age_known);
  // records saved later in a boot that has a clock record are dated in memory too
  CHECK(s2.note_clock(clock_now(9000, 11, 100)) == AddStatus::Stored);
  s2.add_reading(no_clock(11, 50), M_NO2, 0, "manual", "screen", nullptr);
  s2.snapshot(clock_now(9100, 12, 1), &snap);
  CHECK(snap.m[M_NO2].age_known && snap.m[M_NO2].age_s == 150);
  rm_rf(d);
}

static void test_history_and_export() {
  std::string d = temp_dir();
  Store s;
  s.open(d.c_str());
  std::vector<Entry> out;
  s.recent('R', -1, 10, &out);
  CHECK(out.empty());

  // boot 3: two readings and a feeding before the clock, then the clock, then more
  s.add_reading(no_clock(3, 10), M_PH, 7.0f, "manual", "screen", nullptr);
  s.add_care(no_clock(3, 20), "feeding", NO_AMOUNT, "f1");
  s.add_reading(no_clock(3, 30), M_NO3, 10, "manual", "phone", "r1");
  s.note_clock(clock_now(5000, 3, 100));                    // boot 3 began at 4900
  s.add_reading(clock_now(5100, 3, 200), M_PH, 7.2f, "sensor", "probe", nullptr);
  s.add_care(clock_now(5200, 3, 300), "water_change", 30, nullptr);

  s.recent('R', -1, 10, &out);
  CHECK(out.size() == 3);
  CHECK(out[0].metric == M_PH && out[0].epoch == 5100 && !strcmp(out[0].source_type, "sensor"));
  CHECK(out[1].metric == M_NO3 && out[1].epoch == 4930 && !strcmp(out[1].client_ref, "r1") &&
        !strcmp(out[1].source_id, "phone"));
  CHECK(out[2].metric == M_PH && out[2].epoch == 4910);
  s.recent('R', M_PH, 10, &out);
  CHECK(out.size() == 2 && out[0].epoch == 5100 && out[1].epoch == 4910);
  s.recent('R', -1, 1, &out);
  CHECK(out.size() == 1 && out[0].epoch == 5100);
  s.recent('C', -1, 10, &out);
  CHECK(out.size() == 2);
  CHECK(!strcmp(out[0].event_type, "water_change") && out[0].value == 30.0f);
  CHECK(!strcmp(out[1].event_type, "feeding") && out[1].value != out[1].value && out[1].epoch == 4920);

  // export: oldest first, dated, clock records left out
  struct Rows { std::vector<Entry> v; size_t stop_at; } rows{{}, 99};
  auto collect = [](const Entry& e, void* p) {
    Rows& r = *(Rows*)p;
    r.v.push_back(e);
    return r.v.size() < r.stop_at;
  };
  CHECK(s.for_each(collect, &rows));
  CHECK(rows.v.size() == 5);
  CHECK(rows.v[0].type == 'R' && rows.v[0].epoch == 4910);
  CHECK(rows.v[1].type == 'C' && rows.v[1].epoch == 4920);
  CHECK(rows.v[4].type == 'C' && rows.v[4].epoch == 5200);
  rows = {{}, 2};
  s.for_each(collect, &rows);
  CHECK(rows.v.size() == 2);   // stopped early
  rm_rf(d);

  // across segments: the clock record lands in a newer segment than the records it dates
  d = temp_dir();
  Store big;
  big.open(d.c_str());
  big.add_reading(no_clock(4, 1), M_NH3, 0.25f, "manual", "screen", nullptr);
  int n = 0;
  while (count_segments(d) < 2) {
    big.add_care(no_clock(4, 2), "note", NO_AMOUNT, nullptr);
    n++;
  }
  big.note_clock(clock_now(100000, 4, 1000));                // boot 4 began at 99000
  big.recent('R', -1, 5, &out);
  CHECK(out.size() == 1 && out[0].epoch == 99001);
  Store reopened;
  reopened.open(d.c_str());
  reopened.recent('R', -1, 5, &out);
  CHECK(out.size() == 1 && out[0].epoch == 99001);
  reopened.recent('C', -1, 3, &out);
  CHECK(out.size() == 3 && out[0].epoch == 99002);
  rows = {{}, 1};
  reopened.for_each(collect, &rows);
  CHECK(rows.v.size() == 1 && rows.v[0].metric == M_NH3 && rows.v[0].epoch == 99001);
  // records from another format version are never returned
  write_file(d + "/log/00000099.log", "#aquarium-hq log v2\nR,1,1,1,ph,7,manual,screen,\n");
  Store v2;
  v2.open(d.c_str());
  v2.recent('R', M_PH, 5, &out);
  CHECK(out.empty());
  CHECK(n > 1000);
  rm_rf(d);
}

static void test_care_types_list() {
  CHECK(STORE_CARE_TYPE_COUNT == 7);
  std::string d = temp_dir();
  Store s;
  s.open(d.c_str());
  for (int i = 0; i < STORE_CARE_TYPE_COUNT; i++)
    CHECK(s.add_care(clock_now(1000 + i), STORE_CARE_TYPES[i], NO_AMOUNT, nullptr) == AddStatus::Stored);
  rm_rf(d);
}

// ---------------- trends ----------------
static void test_trend() {
  const int64_t T = 1765000000;   // "now"
  const uint32_t DAY = 86400;
  std::string dir = temp_dir();
  Store s;
  CHECK(s.open(dir.c_str()));
  Trend t;
  s.trend(clock_now(T), M_PH, 30 * DAY, &t);
  CHECK(t.n == 0 && t.readings == 0 && t.metric == M_PH && t.window_s == 30 * DAY);

  // pH at 40, 20, 10, 2 and 1 days ago; nitrate in between must not show up
  const int ages[] = {40, 20, 10, 2, 1};
  const float vals[] = {6.6f, 6.8f, 7.4f, 7.0f, 7.2f};
  for (int i = 0; i < 5; i++) {
    CHECK(s.add_reading(clock_now(T - ages[i] * DAY), M_PH, vals[i], "manual", "t", nullptr) == AddStatus::Stored);
    CHECK(s.add_reading(clock_now(T - ages[i] * DAY + 60), M_NO3, 99, "manual", "t", nullptr) == AddStatus::Stored);
  }
  s.trend(clock_now(T), M_PH, 30 * DAY, &t);
  CHECK(t.readings == 4 && t.n == 4 && !t.averaged && t.undated == 0);
  CHECK(t.p[0].age_s == 20 * DAY && t.p[3].age_s == 1 * DAY);    // oldest first
  CHECK_NEAR(t.p[0].value, 6.8f);
  CHECK_NEAR(t.latest, 7.2f);
  CHECK(t.latest_age_s == 1 * DAY);
  CHECK_NEAR(t.min, 6.8f);
  CHECK_NEAR(t.max, 7.4f);
  s.trend(clock_now(T), M_PH, 90 * DAY, &t);
  CHECK(t.readings == 5);
  CHECK_NEAR(t.min, 6.6f);
  s.trend(clock_now(T), M_PH, 12 * 3600, &t);   // nothing in the last 12 h
  CHECK(t.n == 0 && t.readings == 0);
  s.trend(clock_now(T), -1, 30 * DAY, &t);      // bad metric: empty, no crash
  CHECK(t.n == 0);

  // Clockless: one from an earlier boot (can't be dated) and one from this boot (aged by
  // uptime), with no clock now either.
  CHECK(s.add_reading(no_clock(7, 50), M_PH, 6.9f, "manual", "t", nullptr) == AddStatus::Stored);
  CHECK(s.add_reading(no_clock(8, 100), M_PH, 7.1f, "manual", "t", nullptr) == AddStatus::Stored);
  s.trend(no_clock(8, 400), M_PH, 30 * DAY, &t);
  CHECK(t.undated == 1 + 5);     // without a clock now, the dated ones can't be aged either
  CHECK(t.readings == 1 && t.latest_age_s == 300);
  CHECK_NEAR(t.latest, 7.1f);
  rm_rf(dir);

  // Many readings (across segments): averaged into at most TREND_MAX points
  dir = temp_dir();
  Store m;
  CHECK(m.open(dir.c_str()));
  const int N = 6000;   // every 5 min for ~21 days
  for (int i = 0; i < N; i++)
    m.add_reading(clock_now(T - (int64_t)(N - i) * 300), M_TEMP, 78 + (i % 10) * 0.1f, "sensor", "probe1", nullptr);
  CHECK(count_segments(dir) >= 2);
  m.trend(clock_now(T), M_TEMP, 30 * DAY, &t);
  CHECK(t.readings == (uint32_t)N && t.averaged);
  CHECK(t.n >= 66 && t.n <= 68);   // ~21 days of a 30-day window: ~67 of the 96 slices
  CHECK_NEAR(t.min, 78.0f);
  CHECK_NEAR(t.max, 78.9f);
  bool ordered = true, inside = true;
  for (int i = 0; i < t.n; i++) {
    if (i && t.p[i].age_s >= t.p[i - 1].age_s) ordered = false;
    if (t.p[i].value < 78.0f - 1e-3f || t.p[i].value > 78.9f + 1e-3f) inside = false;
  }
  CHECK(ordered && inside);
  // The board's pause hook runs once per segment read (open, history, the import check)
  static int pauses;
  pauses = 0;
  Store::set_pause([] { pauses++; });
  int segs = count_segments(dir);
  Store reopened;
  CHECK(reopened.open(dir.c_str()));
  CHECK(pauses == segs);
  pauses = 0;
  reopened.trend(clock_now(T), M_TEMP, 30 * DAY, &t);
  CHECK(pauses == segs && t.readings == (uint32_t)N);
  Store::set_pause(nullptr);
  m.trend(clock_now(T), M_TEMP, 1 * DAY, &t);    // newest segment only
  CHECK(t.readings == DAY / 300);
  // Old rows imported afterwards (into the newest segment) mustn't stop the reading early,
  // and the recent list stays newest-first by time.
  std::vector<ImportRow> old;
  for (int i = 0; i < 50; i++) {
    ImportRow r = {};
    r.type = 'R';
    r.metric = M_TEMP;
    r.value = 70;
    r.epoch = T - 200 * (int64_t)DAY + i * 3600;
    old.push_back(r);
  }
  std::vector<AddStatus> st;
  CHECK(m.import_rows(old, &st) && st[0] == AddStatus::Stored);
  m.trend(clock_now(T), M_TEMP, 30 * DAY, &t);
  CHECK(t.readings == (uint32_t)N);
  CHECK_NEAR(t.min, 78.0f);
  m.trend(clock_now(T), M_TEMP, 365 * DAY, &t);
  CHECK(t.readings == (uint32_t)N + 50);
  std::vector<Entry> v;
  m.recent('R', M_TEMP, 5, &v);
  CHECK(v.size() == 5 && v[0].epoch == T - 300 && v[4].epoch == T - 5 * 300);
  rm_rf(dir);
}

// ---------------- CSV import ----------------
static ImportRow irow(char type, int metric, const char* event, float v, int64_t epoch, const char* src = "phone") {
  ImportRow r = {};
  r.type = type;
  r.metric = metric;
  snprintf(r.event_type, sizeof r.event_type, "%s", event);
  r.value = v;
  r.epoch = epoch;
  snprintf(r.source_id, sizeof r.source_id, "%s", src);
  return r;
}

static void test_import() {
  const int64_t T = 1765000000;
  const uint32_t DAY = 86400;
  std::string dir = temp_dir();
  Store s;
  CHECK(s.open(dir.c_str()));
  CHECK(s.add_reading(clock_now(T), M_PH, 7.0f, "manual", "touchscreen", "r1") == AddStatus::Stored);
  CHECK(s.add_care(clock_now(T - DAY), "water_change", 25, nullptr) == AddStatus::Stored);

  std::vector<ImportRow> rows = {
    irow('R', M_PH, "", 6.8f, T - 10 * DAY),            // 0 older: stored, not the latest
    irow('R', M_PH, "", 7.0f, T),                       // 1 same as the stored one: duplicate
    irow('R', M_NO3, "", 15, T - 2 * DAY, "bad id!"),   // 2 stored, source_id becomes "csv"
    irow('R', M_NO3, "", 15, T - 2 * DAY),              // 3 twice in one batch: duplicate
    irow('R', M_PH, "", 15, T - DAY),                   // 4 implausible: invalid
    irow('R', M_PH, "", 7.1f, 0),                       // 5 no time: invalid
    irow('C', 0, "water_change", 50, T - 30 * DAY),     // 6 older water change: stored
    irow('C', 0, "dance", NAN, T - DAY),                // 7 unknown event: invalid
    irow('C', 0, "feeding", NAN, T - 3 * DAY),          // 8 stored
  };
  std::vector<AddStatus> st;
  uint32_t before = s.stats().records;
  CHECK(s.import_rows(rows, &st));
  CHECK(st.size() == rows.size());
  const AddStatus S = AddStatus::Stored, D = AddStatus::Duplicate, I = AddStatus::Invalid;
  AddStatus want[] = {S, D, S, D, I, I, S, I, S};
  for (size_t i = 0; i < rows.size(); i++) CHECK(st[i] == want[i]);
  CHECK(s.stats().records == before + 4);

  Snapshot snap;
  s.snapshot(clock_now(T + 60), &snap);
  CHECK_NEAR(snap.m[M_PH].value, 7.0f);                 // the import was older
  CHECK(!strcmp(snap.m[M_PH].source, "manual"));
  CHECK_NEAR(snap.m[M_NO3].value, 15);                  // nothing newer: the import shows
  CHECK(!strcmp(snap.m[M_NO3].source, "import"));
  CHECK(snap.water_change_age_s == (int32_t)(DAY + 60)); // not the older imported one
  CHECK(snap.feeding_age_s == (int32_t)(3 * DAY + 60));  // none on the device: the import shows

  // a newer import does become the latest
  CHECK(s.import_rows({irow('R', M_PH, "", 7.4f, T + 30)}, &st) && st[0] == S);
  s.snapshot(clock_now(T + 60), &snap);
  CHECK_NEAR(snap.m[M_PH].value, 7.4f);

  // imports don't push phone retry refs out of the 128-ref memory
  std::vector<ImportRow> many;
  for (int i = 0; i < 300; i++) many.push_back(irow('R', M_NO2, "", 0, T - 40 * DAY + i * 60));
  CHECK(s.import_rows(many, &st));
  CHECK(s.add_reading(clock_now(T + 90), M_PH, 7.0f, "manual", "touchscreen", "r1") == AddStatus::Duplicate);

  // the same rows again after a restart: all duplicates (index rebuilt from the log),
  // and the latest values come back the same
  Store s2;
  CHECK(s2.open(dir.c_str()));
  CHECK(s2.stats().records == s.stats().records);
  Snapshot snap2;
  s2.snapshot(clock_now(T + 60), &snap2);
  CHECK_NEAR(snap2.m[M_PH].value, 7.4f);
  CHECK_NEAR(snap2.m[M_NO3].value, 15);
  CHECK(snap2.water_change_age_s == (int32_t)(DAY + 60));
  CHECK(snap2.feeding_age_s == (int32_t)(3 * DAY + 60));
  CHECK(s2.import_rows(rows, &st));
  int dups = 0;
  for (AddStatus a : st) dups += a == D;
  CHECK(dups == 6);   // 4 stored before + the 2 duplicates; the invalid ones stay invalid
  s2.import_end();
  CHECK(s2.import_rows(many, &st) && st[0] == D && st[299] == D);

  // Recent: newest by time, so the old imports don't push the device's own readings out
  std::vector<Entry> v;
  s2.recent('R', -1, 3, &v);
  CHECK(v.size() == 3);
  CHECK(v[0].epoch == T + 30 && v[1].epoch == T && v[2].epoch == T - 2 * DAY);
  s2.recent('R', M_NO2, 2, &v);
  CHECK(v.size() == 2 && v[0].epoch == T - 40 * DAY + 299 * 60 && v[1].epoch == T - 40 * DAY + 298 * 60);

  // exported rows of the imported data carry source_type import and a csv: ref
  s2.recent('R', M_NO3, 5, &v);
  CHECK(v.size() == 1 && !strcmp(v[0].source_type, "import") && !strcmp(v[0].source_id, "csv"));
  CHECK(!strncmp(v[0].client_ref, "csv:", 4) && v[0].epoch == T - 2 * DAY);
  rm_rf(dir);
}

static std::string idstr(const EntryId& id) {
  char b[24];
  entry_id_format(id, b, sizeof b);
  return b;
}
static EntryId mkid(uint32_t seg, uint32_t line) { EntryId i; i.seg = seg; i.line = line; return i; }

static void test_entry_ids() {
  EntryId id;
  CHECK(entry_id_parse("3.142", &id) && id.seg == 3 && id.line == 142);
  CHECK(idstr(id) == "3.142");
  for (const char* bad : {"", "3", "3.", ".4", "0.1", "1.0", "a.1", "1.2x", "-1.2", "1.-2", " 1.2", "1.2.3"})
    CHECK(!entry_id_parse(bad, &id));
  CHECK(!entry_id_parse(nullptr, &id));

  std::string d = temp_dir();
  Store s;
  s.open(d.c_str());
  EntryId a, b, c;
  CHECK(s.add_reading(no_clock(1, 5), M_PH, 7.0f, "manual", "screen", nullptr, &a) == AddStatus::Stored);
  CHECK(s.note_clock(clock_now(1000, 1, 10)) == AddStatus::Stored);   // line 2: clock records count
  CHECK(s.add_care(clock_now(1001, 1, 11), "feeding", NO_AMOUNT, nullptr, &b) == AddStatus::Stored);
  CHECK(idstr(a) == "1.1" && idstr(b) == "1.3");
  std::vector<ImportRow> rows = {irow('R', M_NO3, "", 10, 500), irow('R', M_NO3, "", 15, 600)};
  std::vector<AddStatus> st;
  CHECK(s.import_rows(rows, &st));
  // a power cut tore the next line; it becomes line 6 when closed off, the next record line 7
  write_file(d + "/log/00000001.log", "R,1100,1,2", "ab");
  Store s2;
  s2.open(d.c_str());
  CHECK(s2.add_reading(clock_now(1200, 2, 5), M_PH, 7.2f, "manual", "screen", nullptr, &c) == AddStatus::Stored);
  CHECK(idstr(c) == "1.7");
  // the ids read back from the log are the same as the ones handed out
  Store s3;
  s3.open(d.c_str());
  std::vector<Entry> v;
  s3.recent('R', -1, 10, &v);
  CHECK(v.size() == 4 && idstr(v[0].id) == "1.7" && idstr(v[1].id) == "1.1");   // dated by the clock: 995
  CHECK(idstr(v[2].id) == "1.5" && idstr(v[3].id) == "1.4");   // the older imports, by time
  s3.recent('C', -1, 10, &v);
  CHECK(v.size() == 1 && idstr(v[0].id) == "1.3");
  rm_rf(d);
}

static void test_void() {
  const int64_t T = 1733300000;
  const uint32_t DAY = 86400;
  std::string d = temp_dir();
  std::string seg = d + "/log/00000001.log";
  Snapshot snap;
  EntryId ph1, ph2, fed1, fed2, temp;
  {
    Store s;
    s.open(d.c_str());
    s.add_reading(clock_now(T - 2 * DAY), M_PH, 7.0f, "manual", "screen", nullptr, &ph1);
    s.add_reading(clock_now(T - DAY), M_PH, 8.4f, "manual", "screen", nullptr, &ph2);   // typo
    s.add_care(clock_now(T - 3 * DAY), "feeding", NO_AMOUNT, nullptr, &fed1);
    s.add_care(clock_now(T - 60), "feeding", NO_AMOUNT, nullptr, &fed2);                // mis-tap
    s.add_reading(clock_now(T - 30), M_TEMP, 78, "sensor", "probe1", nullptr, &temp);

    // undo the typo: pH falls back to the one before
    CHECK(s.void_entry(clock_now(T), ph2) == AddStatus::Stored);
    CHECK(read_file(seg).find("V," + std::to_string(T) + ",1,100,1.2\n") != std::string::npos);
    CHECK(read_file(seg).find("R," + std::to_string(T - DAY) + ",1,100,ph,8.4,") != std::string::npos);   // never rewritten
    s.snapshot(clock_now(T + 60), &snap);
    CHECK(snap.m[M_PH].valid && snap.m[M_PH].value == 7.0f && snap.m[M_PH].age_s == 2 * DAY + 60);
    CHECK(s.void_entry(clock_now(T), ph2) == AddStatus::Duplicate);   // a retry stores nothing
    CHECK(s.stats().records == 5 && s.stats().voided == 1);

    // undo the mis-tapped feeding, then the other one: none left
    CHECK(s.void_entry(no_clock(1, 200), fed2) == AddStatus::Stored);   // works without a clock
    s.snapshot(clock_now(T + 60), &snap);
    CHECK(snap.feeding_age_s == (int32_t)(3 * DAY + 60));
    CHECK(s.void_entry(clock_now(T), fed1) == AddStatus::Stored);
    s.snapshot(clock_now(T + 60), &snap);
    CHECK(snap.feeding_age_s == -1);

    // voiding something that isn't the latest leaves the latest alone
    CHECK(s.void_entry(clock_now(T), ph1) == AddStatus::Stored);
    s.snapshot(clock_now(T + 60), &snap);
    CHECK(!snap.m[M_PH].valid && snap.m[M_TEMP].value == 78.0f);

    // only readings and care events can be voided
    CHECK(s.void_entry(clock_now(T), mkid(1, 99)) == AddStatus::Invalid);   // no such line
    CHECK(s.void_entry(clock_now(T), mkid(2, 1)) == AddStatus::Invalid);    // no such segment
    CHECK(s.void_entry(clock_now(T), mkid(1, 6)) == AddStatus::Invalid);    // a V line
    CHECK(s.void_entry(clock_now(T), EntryId()) == AddStatus::Invalid);

    // history, trends and the export leave them out
    std::vector<Entry> v;
    s.recent('R', -1, 10, &v);
    CHECK(v.size() == 1 && v[0].metric == M_TEMP);
    s.recent('C', -1, 10, &v);
    CHECK(v.empty());
    Trend t;
    s.trend(clock_now(T + 60), M_PH, 30 * DAY, &t);
    CHECK(t.readings == 0);
    int n = 0, all = 0;
    s.for_each([](const Entry&, void* p) { ++*(int*)p; return true; }, &n);
    s.for_each([](const Entry&, void* p) { ++*(int*)p; return true; }, &all, true);
    CHECK(n == 1 && all == 5);
  }
  // after a restart: the same
  Store s;
  CHECK(s.open(d.c_str()));
  CHECK(s.stats().records == 5 && s.stats().voided == 4 && s.stats().skipped_lines == 0);
  s.snapshot(clock_now(T + 60), &snap);
  CHECK(!snap.m[M_PH].valid && snap.feeding_age_s == -1 && snap.m[M_TEMP].value == 78.0f);
  CHECK(s.void_entry(clock_now(T), ph2) == AddStatus::Duplicate);
  // re-importing an old export doesn't bring a voided entry back
  std::vector<AddStatus> st;
  CHECK(s.import_rows({irow('R', M_PH, "", 8.4f, T - DAY)}, &st) && st[0] == AddStatus::Duplicate);
  rm_rf(d);
}

// Undoing the latest when an import is involved gives what loading the log would.
static void test_void_with_imports() {
  const int64_t T = 1733300000;
  const uint32_t DAY = 86400;
  std::string d = temp_dir();
  Store s;
  s.open(d.c_str());
  EntryId own_old, own_new;
  s.add_reading(clock_now(T - 10 * DAY), M_PH, 7.2f, "manual", "screen", nullptr, &own_old);
  s.add_reading(clock_now(T), M_PH, 7.0f, "manual", "screen", nullptr, &own_new);
  std::vector<AddStatus> st;
  CHECK(s.import_rows({irow('R', M_PH, "", 6.8f, T - 5 * DAY)}, &st) && st[0] == AddStatus::Stored);
  Snapshot snap;
  s.snapshot(clock_now(T + 1), &snap);
  CHECK(snap.m[M_PH].value == 7.0f);                 // the import is older
  CHECK(s.void_entry(clock_now(T + 1), own_new) == AddStatus::Stored);
  s.snapshot(clock_now(T + 1), &snap);
  CHECK(snap.m[M_PH].value == 6.8f && !strcmp(snap.m[M_PH].source, "import"));   // newer than 7.2
  Store s2;
  s2.open(d.c_str());
  s2.snapshot(clock_now(T + 1), &snap);
  CHECK(snap.m[M_PH].value == 6.8f);
  // void the import too: back to the old reading of the device's own
  std::vector<Entry> v;
  s2.recent('R', M_PH, 5, &v);
  CHECK(v.size() == 2 && v[0].value == 6.8f);
  CHECK(s2.void_entry(clock_now(T + 2), v[0].id) == AddStatus::Stored);
  s2.snapshot(clock_now(T + 2), &snap);
  CHECK(snap.m[M_PH].value == 7.2f && !strcmp(snap.m[M_PH].source, "manual"));
  rm_rf(d);
}

int main() {
  test_metrics();
  test_empty_store();
  test_add_and_snapshot();
  test_survives_restart();
  test_ages_without_clock();
  test_clock_correction();
  test_history_and_export();
  test_care_types_list();
  test_trend();
  test_import();
  test_entry_ids();
  test_void();
  test_void_with_imports();
  test_file_format();
  test_client_ref();
  test_validation();
  test_torn_last_line();
  test_unknown_lines_and_versions();
  test_segment_rollover();
  test_write_failure();
  test_open_failure();
  printf("%d checks, %d failed\n", g_checks, g_fail);
  return g_fail ? 1 : 0;
}
