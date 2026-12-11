// Edge cases of the small pieces the rest relies on: thresholds (generated from metrics.cpp,
// never copied), entry ids, field limits, ages, CSV import as spreadsheets write it, and
// randomized export / import round-trips (fixed seed, printed on failure).
//   ./build/test_edges -tc="*round-trip*"
#include "api_json.h"
#include "metrics.h"
#include "store.h"
#include "test_support.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

using test::TempDir;

static Now clock_now(int64_t epoch, uint32_t boot = 1, uint32_t up = 100) { return {true, epoch, boot, up}; }
static const float INF = INFINITY;

// ---------------- thresholds, from metrics.cpp itself ----------------
TEST_CASE("edges: every metric's ranges are nested and its boundaries land on the right level") {
  for (int id = 0; id < M_COUNT; id++) {
    const MetricSpec& s = metric_spec(id);
    CAPTURE(s.key);
    CHECK(metric_from_key(s.key) == id);
    CHECK((strlen(s.label) > 0 && strlen(s.unit) > 0));
    // plausible contains warning contains ok
    CHECK(s.plaus_min <= s.warn_min);
    CHECK(s.warn_min <= s.ok_min);
    CHECK(s.ok_min <= s.ok_max);
    CHECK(s.ok_max <= s.warn_max);
    CHECK(s.warn_max <= s.plaus_max);

    // boundaries are inclusive; one float step outside moves to the next level
    const float below_ok = nextafterf(s.ok_min, -INF), above_ok = nextafterf(s.ok_max, INF);
    const float below_warn = nextafterf(s.warn_min, -INF), above_warn = nextafterf(s.warn_max, INF);
    CHECK(metric_level(id, s.ok_min) == L_OK);
    CHECK(metric_level(id, s.ok_max) == L_OK);
    CHECK(metric_level(id, (s.ok_min + s.ok_max) / 2) == L_OK);
    CHECK(metric_level(id, above_ok) == (above_ok <= s.warn_max ? L_WARNING : L_ALERT));
    CHECK(metric_level(id, below_ok) == (below_ok >= s.warn_min ? L_WARNING : L_ALERT));
    CHECK(metric_level(id, s.warn_max) == (s.warn_max == s.ok_max ? L_OK : L_WARNING));
    CHECK(metric_level(id, s.warn_min) == (s.warn_min == s.ok_min ? L_OK : L_WARNING));
    CHECK(metric_level(id, above_warn) == L_ALERT);
    CHECK(metric_level(id, below_warn) == L_ALERT);
    CHECK(metric_level(id, s.plaus_max) == (s.plaus_max <= s.warn_max ? L_WARNING : L_ALERT));
    CHECK(metric_level(id, NAN) == L_ALERT);   // never stored (not plausible), never "ok"

    // plausible: inclusive, nothing outside, no NaN or infinity
    CHECK(metric_plausible(id, s.plaus_min));
    CHECK(metric_plausible(id, s.plaus_max));
    CHECK(!metric_plausible(id, nextafterf(s.plaus_min, -INF)));
    CHECK(!metric_plausible(id, nextafterf(s.plaus_max, INF)));
    CHECK(!metric_plausible(id, NAN));
    CHECK(!metric_plausible(id, INF));
    CHECK(!metric_plausible(id, -INF));
  }
  CHECK(std::string(level_name(L_OK)) == "ok");
  CHECK(std::string(level_name(L_WARNING)) == "warning");
  CHECK(std::string(level_name(L_ALERT)) == "alert");
}

// As the log stores a value ("%.6g") and reads it back: what the screen and phone show.
static float as_stored(float v) {
  char b[24];
  snprintf(b, sizeof b, "%.6g", v);
  return strtof(b, nullptr);
}

TEST_CASE("regression: a reading is shown rounded across a threshold (pH 7.55 as 7.5, warning)") {
  char b[24];
  CHECK(std::string(metric_format(M_PH, as_stored(7.55f), b, sizeof b)) == "7.55");
  CHECK(std::string(metric_format(M_PH, as_stored(6.45f), b, sizeof b)) == "6.45");
  CHECK(std::string(metric_format(M_PH, 7.0f, b, sizeof b)) == "7.0");
  CHECK(std::string(metric_format(M_TEMP, as_stored(82.05f), b, sizeof b)) == "82.05");
  CHECK(std::string(metric_format(M_TEMP, as_stored(78.4f), b, sizeof b)) == "78.4");
  CHECK(std::string(metric_format(M_NH3, 0.0f, b, sizeof b)) == "0");
  CHECK(std::string(metric_format(M_NH3, as_stored(0.251f), b, sizeof b)) == "0.251");
  CHECK(std::string(metric_format(M_NO3, as_stored(20.4f), b, sizeof b)) == "20.4");
  CHECK(std::string(metric_format(M_NH3, as_stored(0.000123f), b, sizeof b)) == "0.000123");
  CHECK(std::string(metric_format(M_NH3, as_stored(1e-7f), b, sizeof b)) == "1e-07");   // not "0"
  // Every stored value with up to 3 decimals across each plausible range: what's shown reads
  // back as the same value, so it has the same status.
  for (int id = 0; id < M_COUNT; id++) {
    const MetricSpec& s = metric_spec(id);
    CAPTURE(s.key);
    for (long k = 0; s.plaus_min + k * 0.001f <= s.plaus_max; k++) {
      float v = as_stored(s.plaus_min + k * 0.001f);
      metric_format(id, v, b, sizeof b);
      if (strtof(b, nullptr) != v || metric_level(id, strtof(b, nullptr)) != metric_level(id, v)) {
        CAPTURE(v);
        CAPTURE(b);
        FAIL("shown value isn't the stored one");
      }
    }
  }
}

TEST_CASE("edges: metric keys are exact") {
  for (const char* k : {"", "PH", "ph ", " ph", "Ph", "temperature", "ph_ppm", "tds_ppm"}) {
    CAPTURE(k);
    CHECK(metric_from_key(k) == -1);
  }
  CHECK(metric_from_key(nullptr) == -1);
  for (int i = 0; i < M_COUNT; i++)
    for (int j = i + 1; j < M_COUNT; j++) CHECK(strcmp(metric_spec(i).key, metric_spec(j).key) != 0);
}

// ---------------- entry ids ----------------
TEST_CASE("edges: entry ids at and past their limits") {
  struct Case { const char* text; bool ok; uint32_t seg, line; };
  const Case cases[] = {
    {"1.1", true, 1, 1},
    {"99999999.4294967295", true, 99999999u, 4294967295u},
    {"007.010", true, 7, 10},          // leading zeros: same entry
    {"100000000.1", false, 0, 0},      // segment numbers have 8 digits
    {"1.4294967296", false, 0, 0},     // past 32 bits (also where unsigned long is 32 bits)
    {"1.99999999999999999999", false, 0, 0},
    {"0.1", false, 0, 0}, {"1.0", false, 0, 0},
    {"", false, 0, 0}, {".", false, 0, 0}, {"1.", false, 0, 0}, {".1", false, 0, 0},
    {"x.2", false, 0, 0}, {"1.x", false, 0, 0}, {"1..2", false, 0, 0}, {"1.2.3", false, 0, 0},
    {"-1.2", false, 0, 0}, {"+1.2", false, 0, 0}, {"1.-2", false, 0, 0}, {"1.+2", false, 0, 0},
    {" 1.2", false, 0, 0}, {"1.2 ", false, 0, 0}, {"1. 2", false, 0, 0}, {"1e2.3", false, 0, 0},
  };
  for (const Case& c : cases) {
    CAPTURE(c.text);
    EntryId id;
    bool ok = entry_id_parse(c.text, &id);
    CHECK(ok == c.ok);
    if (ok && c.ok) CHECK((id.seg == c.seg && id.line == c.line));
  }
  EntryId id;
  CHECK(!entry_id_parse(nullptr, &id));
  char buf[24];
  entry_id_format({99999999u, 4294967295u}, buf, sizeof buf);
  CHECK(std::string(buf) == "99999999.4294967295");
  CHECK((entry_id_parse(buf, &id) && id.seg == 99999999u && id.line == 4294967295u));
}

// ---------------- field limits (nothing is escaped: bad fields are refused) ----------------
TEST_CASE("edges: ids, refs and amounts at their limits; commas never reach the log") {
  TempDir d("aqhq-edges");
  Store s;
  REQUIRE(s.open(d.path.c_str()));
  const Now now = clock_now(1767283200);
  const std::string id40(40, 'a'), id41(41, 'a');
  CHECK(s.add_reading(now, M_PH, 7, "manual", id40.c_str(), id40.c_str()) == AddStatus::Stored);
  CHECK(s.add_reading(now, M_PH, 7, "manual", id41.c_str(), nullptr) == AddStatus::Invalid);
  CHECK(s.add_reading(now, M_PH, 7, "manual", "phone", id41.c_str()) == AddStatus::Invalid);
  CHECK(s.add_reading(now, M_PH, 7, "manual", "Az09._:-", "Az09._:-") == AddStatus::Stored);
  for (const char* bad : {"a,b", "a b", "a\nb", "a\"b", "é", "a/b"}) {
    CAPTURE(bad);
    CHECK(s.add_reading(now, M_PH, 7, "manual", bad, nullptr) == AddStatus::Invalid);
    CHECK(s.add_reading(now, M_PH, 7, "manual", "phone", bad) == AddStatus::Invalid);
    CHECK(s.add_care(now, "feeding", NAN, bad) == AddStatus::Invalid);
  }
  CHECK(s.add_reading(now, M_PH, 7, "", "phone", nullptr) == AddStatus::Invalid);
  CHECK(s.add_reading(now, M_PH, 7, "Manual", "phone", nullptr) == AddStatus::Invalid);
  CHECK(s.add_reading(now, M_PH, 7, "manual", "", nullptr) == AddStatus::Invalid);
  CHECK(s.add_care(now, "water_change", 0, nullptr) == AddStatus::Stored);
  CHECK(s.add_care(now, "water_change", 100, nullptr) == AddStatus::Stored);
  CHECK(s.add_care(now, "water_change", nextafterf(100, INF), nullptr) == AddStatus::Invalid);
  CHECK(s.add_care(now, "water_change", -0.001f, nullptr) == AddStatus::Invalid);
  CHECK(s.add_care(now, "Feeding", NAN, nullptr) == AddStatus::Invalid);
  CHECK(s.add_care(now, "feeding,water_change", NAN, nullptr) == AddStatus::Invalid);
  CHECK(s.stats().records == 4);
}

TEST_CASE("edges: an over-long line is skipped but still counts for the ids after it") {
  TempDir d("aqhq-edges");
  {
    Store s;
    REQUIRE(s.open(d.path.c_str()));   // creates log/
  }
  FILE* f = fopen((d.path + "/log/00000001.log").c_str(), "wb");
  REQUIRE(f);
  fprintf(f, "#aquarium-hq log v1\nR,1000,1,1,ph,7,manual,phone,\n");
  fprintf(f, "R,1001,1,2,ph,7.1,manual,%s,\n", std::string(400, 'x').c_str());   // 400+ characters
  fprintf(f, "R,1002,1,3,ph,7.2,manual,phone,\n");
  fclose(f);
  Store s;
  REQUIRE(s.open(d.path.c_str()));
  CHECK(s.stats().records == 2);
  CHECK(s.stats().skipped_lines == 1);
  std::vector<Entry> v;
  s.recent('R', M_PH, 10, &v);
  REQUIRE(v.size() == 2);
  CHECK((v[0].id.line == 3 && v[0].value == 7.2f));   // line 2 was the long one
  CHECK((v[1].id.line == 1 && v[1].value == 7.0f));
  EntryId next;
  REQUIRE(s.add_reading(clock_now(1003), M_PH, 7.3f, "manual", "phone", nullptr, &next) == AddStatus::Stored);
  CHECK(next.line == 4);
}

// ---------------- ages ----------------
TEST_CASE("edges: ages with and without a clock, and a clock that went backwards") {
  uint32_t age = 99;
  const Now now = clock_now(1767283200, 5, 1000);
  CHECK((Store::age_of(1767283200 - 90, 5, 10, now, &age) && age == 90));
  CHECK((Store::age_of(1767283200 + 3600, 5, 10, now, &age) && age == 0));   // saved "in the future": 0, never negative
  CHECK((Store::age_of(0, 5, 400, now, &age) && age == 600));                 // no clock then: uptime in this boot
  CHECK(!Store::age_of(0, 4, 400, now, &age));                                 // another boot, no clock: unknown
  CHECK(age == 0);
  CHECK(!Store::age_of(0, 5, 2000, now, &age));                                // uptime can't run backwards
  const Now no_clock = {false, 0, 5, 1000};
  CHECK((Store::age_of(1767283200, 5, 400, no_clock, &age) && age == 600));   // the clock is gone, uptime still works
  CHECK(!Store::age_of(1767283200, 4, 400, no_clock, &age));
}

// ---------------- CSV import as people produce it ----------------
static CsvColumns columns(const char* header) {
  CsvColumns c;
  char err[160] = "";
  INFO(err);
  REQUIRE(api_csv_columns(header, &c, err, sizeof err));
  return c;
}
// One row through the importer: 1 stored-able, 0 undated or blank, -1 rejected (err set).
static int row(const CsvColumns& c, const char* text, ImportRow* out, std::string* err = nullptr) {
  char buf[512], e[160] = "";
  snprintf(buf, sizeof buf, "%s", text);
  int r = api_csv_import_row(buf, c, out, e, sizeof e);
  if (err) *err = e;
  return r;
}

TEST_CASE("edges: CSV headers: byte-order mark, quotes, spaces, CRLF, extra and missing columns") {
  const char* ok_headers[] = {
    "\xEF\xBB\xBFtime_utc,epoch,type,metric_or_event,value,unit",   // Excel "CSV UTF-8"
    "\"type\",\"metric_or_event\",\"value\",\"epoch\"",
    " type , metric_or_event , value , epoch \r",
    "notes,type,metric_or_event,value,time_utc,extra,more",
  };
  for (const char* h : ok_headers) {
    CAPTURE(h);
    CsvColumns c;
    char err[160];
    CHECK(api_csv_columns(h, &c, err, sizeof err));
  }
  for (const char* h : {"type,metric_or_event,epoch", "type,value,epoch", "metric_or_event,value,epoch",
                        "type,metric_or_event,value", "", "Type,Metric_or_event,Value,Epoch"}) {
    CAPTURE(h);
    CsvColumns c;
    char err[160] = "";
    CHECK(!api_csv_columns(h, &c, err, sizeof err));
    CHECK(strstr(err, "needs columns") != nullptr);
  }
}

TEST_CASE("edges: CSV rows: CRLF, quotes, spaces, units, values") {
  const CsvColumns c = columns("time_utc,epoch,type,metric_or_event,value,unit,source_id");
  ImportRow r;
  std::string err;
  CHECK(row(c, ",1767283200,reading,ph,7.2,pH,phone\r", &r) == 1);
  CHECK((r.type == 'R' && r.metric == M_PH && r.value == 7.2f && r.epoch == 1767283200 && !strcmp(r.source_id, "phone")));
  CHECK(row(c, "\"\",\"1767283200\",\"reading\",\"temperature_f\",\"78.5\",\"°F\",\"probe1\"", &r) == 1);
  CHECK((r.metric == M_TEMP && r.value == 78.5f));
  CHECK(row(c, " , 1767283200 , reading , ph , +7.2 , pH ,  ", &r) == 1);
  CHECK(r.value == 7.2f);
  CHECK(row(c, ",1767283200,reading,ph,7.2,,", &r) == 1);              // no unit: fine
  CHECK(row(c, ",1767283200,reading,ph,7.2", &r) == 1);                // short row: missing columns are empty
  CHECK(row(c, ",1767283200,reading,ph,7.2,pH,phone,extra,columns", &r) == 1);
  CHECK(row(c, "", &r) == 0);
  CHECK(row(c, " \r", &r) == 0);

  struct Bad { const char* text; const char* error; };
  const Bad bad[] = {
    {",1767283200,reading,ph,\"7,2\",pH,phone", "value must be a number"},   // decimal comma
    {",1767283200,reading,ph,,pH,phone", "value must be a number"},
    {",1767283200,reading,ph,seven,pH,phone", "value must be a number"},
    {",1767283200,reading,ph,7.2 pH,pH,phone", "value must be a number"},
    {",1767283200,reading,ph,15,pH,phone", "ph must be between 0 and 14"},
    {",1767283200,reading,ph,inf,pH,phone", "ph must be between 0 and 14"},
    {",1767283200,reading,ph,nan,pH,phone", "ph must be between 0 and 14"},
    {",1767283200,reading,temperature_f,25,C,phone", "temperature_f must be in °F"},
    {",1767283200,reading,tds_ppm,100,ppm,phone", "unknown metric 'tds_ppm'"},
    {",1767283200,Reading,ph,7,pH,phone", "type must be reading or care, not 'Reading'"},
    {",1767283200,care,dance,,,", "unknown care event 'dance'"},
    {",1767283200,care,water_change,25%,%,", "amount must be a number"},
    {",1767283200,care,water_change,101,%,", "amount must be 0-100 %"},
  };
  for (const Bad& b : bad) {
    CAPTURE(b.text);
    CHECK(row(c, b.text, &r, &err) == -1);
    CHECK(err == b.error);
  }
  CHECK(row(c, ",1767283200,care,feeding,,,", &r) == 1);
  CHECK((r.type == 'C' && r.value != r.value));   // no amount
  CHECK(row(c, ",1767283200,care,water_change,30,%,", &r) == 1);
  CHECK(r.value == 30);
}

// A pH row with this time_utc (and epoch): its time, 0 if undated, -1 if rejected.
static int64_t when(const char* time_utc, const char* epoch = "") {
  static const CsvColumns c = columns("time_utc,epoch,type,metric_or_event,value");
  char text[160];
  snprintf(text, sizeof text, "%s,%s,reading,ph,7", time_utc, epoch);
  ImportRow r;
  int got = row(c, text, &r);
  return got == 1 ? r.epoch : got == 0 ? 0 : -1;
}

TEST_CASE("edges: CSV times: epoch first, then time_utc; leap days, year ends, bad dates, offsets") {
  CHECK(when("2026-01-01T16:00:00Z") == 1767283200);
  CHECK(when("2026-01-01 16:00:00") == 1767283200);
  CHECK(when("1970-01-01T00:00:01Z") == 1);
  CHECK(when("2024-02-29T00:00:00Z") == 1709164800);    // leap day
  CHECK(when("2025-12-31T23:59:59Z") == 1767225599);    // last second of a year
  CHECK(when("2026-01-01T00:00:00Z") == 1767225600);
  CHECK(when("2096-02-29T00:00:00Z") == 3981312000);    // leap day near the limit
  CHECK(when("2099-12-31T23:59:59Z") == STORE_MAX_EPOCH - 1);
  CHECK(when("2100-01-01T00:00:00Z") == -1);            // stored times end at 2100
  CHECK(when("", "4102444800") == -1);
  CHECK(when("2026-01-01T16:00:00Z", "1767000000") == 1767000000);   // epoch wins
  CHECK(when("2026-01-01T16:00:00Z", "1.7673E+09") == 1767283200);   // a spreadsheet's epoch: use time_utc
  // times that can't be placed are undated (skipped), not misplaced
  CHECK(when("") == 0);
  CHECK(when("2026-01-01") == 0);
  CHECK(when("01/01/2026 16:00") == 0);
  CHECK(when("2026-13-01T00:00:00Z") == 0);
  CHECK(when("2026-01-01T24:00:00Z") == 0);
  CHECK(when("2026-01-01T16:00:00+00:00") == 1767283200);
  CHECK(when("2026-01-01T16:00:00.000Z") == 1767283200);       // JavaScript's toISOString
  CHECK(when("2026-01-01T16:00:00.75+01:00") == 1767283200 - 3600);
  CHECK(when("2026-01-01T16:00:00+15:00") == 0);               // no such offset
  CHECK(when("2026-01-01T16:00:00+05") == 0);
}

TEST_CASE("regression: CSV import stored impossible dates and ignored what followed the time") {
  // a day the month doesn't have was rolled into the next month (2026-02-30 became March 2)
  CHECK(when("2026-02-30T00:00:00Z") == 0);
  CHECK(when("2025-02-29T00:00:00Z") == 0);   // not a leap year
  CHECK(when("2026-04-31T00:00:00Z") == 0);
  CHECK(when("2100-02-29T00:00:00Z") == 0);   // 2100 isn't a leap year
  // a UTC offset was dropped (stored 5 hours off) and junk after the time was taken as UTC
  CHECK(when("2026-01-01T16:00:00+05:00") == 1767283200 - 5 * 3600);
  CHECK(when("2026-01-01T16:00:00-0330") == 1767283200 + 3 * 3600 + 30 * 60);
  CHECK(when("2026-01-01T16:00:00 EST") == 0);
  CHECK(when("2026-01-01T16:00:00Zjunk") == 0);
}

// ---------------- CSV export ----------------
TEST_CASE("edges: CSV export rows: times, units, statuses, empty fields, a buffer too small") {
  Entry e = {};
  e.type = 'R';
  e.metric = M_PH;
  e.value = 8.2f;
  e.epoch = 1709164800;   // 2024-02-29T00:00:00Z
  e.boot = 3;
  e.up_s = 40;
  snprintf(e.source_type, sizeof e.source_type, "manual");
  snprintf(e.source_id, sizeof e.source_id, "phone");
  snprintf(e.client_ref, sizeof e.client_ref, "r1");
  char buf[256];
  REQUIRE(api_csv_row(e, buf, sizeof buf) > 0);
  CHECK(std::string(buf) == "2024-02-29T00:00:00Z,1709164800,reading,ph,8.2,pH,alert,manual,phone,r1,3,40\n");
  e.epoch = 0;   // undated
  REQUIRE(api_csv_row(e, buf, sizeof buf) > 0);
  CHECK(std::string(buf) == ",,reading,ph,8.2,pH,alert,manual,phone,r1,3,40\n");
  e.epoch = 1767225599;
  e.metric = M_TEMP;
  e.value = 78.123456f;
  REQUIRE(api_csv_row(e, buf, sizeof buf) > 0);
  CHECK(std::string(buf) == "2025-12-31T23:59:59Z,1767225599,reading,temperature_f,78.1235,°F,ok,manual,phone,r1,3,40\n");

  Entry c = {};
  c.type = 'C';
  c.epoch = 1767225600;
  c.value = NAN;
  snprintf(c.event_type, sizeof c.event_type, "feeding");
  REQUIRE(api_csv_row(c, buf, sizeof buf) > 0);
  CHECK(std::string(buf) == "2026-01-01T00:00:00Z,1767225600,care,feeding,,,,,,,0,0\n");
  c.value = 25;
  snprintf(c.event_type, sizeof c.event_type, "water_change");
  REQUIRE(api_csv_row(c, buf, sizeof buf) > 0);
  CHECK(std::string(buf) == "2026-01-01T00:00:00Z,1767225600,care,water_change,25,%,,,,,0,0\n");

  size_t need = strlen(buf);
  CHECK(api_csv_row(c, buf, need) == 0);       // no room for the terminator
  CHECK(api_csv_row(c, buf, need + 1) == need);
}

// ---------------- randomized round-trips ----------------
// xorshift64*: the same numbers on every platform for a seed.
struct Rng {
  uint64_t s;
  uint64_t next() { s ^= s >> 12; s ^= s << 25; s ^= s >> 27; return s * 2685821657736338717ULL; }
  double unit() { return (next() >> 11) * (1.0 / 9007199254740992.0); }
  int below(int n) { return (int)(next() % (uint64_t)n); }
};

static float random_value(Rng& g, const MetricSpec& m) {
  switch (g.below(6)) {
    case 0: return m.plaus_min;
    case 1: return m.plaus_max;
    case 2: { const float b[] = {m.ok_min, m.ok_max, m.warn_min, m.warn_max}; return b[g.below(4)]; }
    case 3: return (float)(m.plaus_min + g.unit() * (m.plaus_max - m.plaus_min));   // all the digits a float has
    default: {
      double v = m.plaus_min + g.unit() * (m.plaus_max - m.plaus_min), p = pow(10, g.below(4));
      return (float)(floor(v * p + 0.5) / p);   // 0-3 decimals, as people type them
    }
  }
}

static std::string export_csv(const Store& s) {
  std::string out = api_csv_header();
  s.for_each([](const Entry& e, void* ctx) {
    char row[256];
    size_t n = api_csv_row(e, row, sizeof row);
    REQUIRE(n > 0);
    ((std::string*)ctx)->append(row, n);
    return true;
  }, &out);
  return out;
}

// The columns that describe the reading itself (not where it came from or which boot).
static std::vector<std::string> essence(const std::string& csv) {
  std::vector<std::string> rows;
  size_t pos = csv.find('\n') + 1;
  while (pos < csv.size()) {
    size_t e = csv.find('\n', pos);
    std::string line = csv.substr(pos, e - pos), cols;
    int field = 0;
    for (char ch : line) {
      if (ch == ',') { field++; if (field < 7) cols += ch; continue; }
      if (field < 7) cols += ch;   // time_utc, epoch, type, metric_or_event, value, unit, status
    }
    rows.push_back(cols);
    pos = e + 1;
  }
  return rows;
}

struct ImportCount { int stored = 0, duplicates = 0, other = 0, rows = 0; };
static ImportCount import_csv(Store& s, const std::string& csv) {
  CsvColumns c = columns(csv.substr(0, csv.find('\n')).c_str());
  std::vector<ImportRow> rows;
  size_t pos = csv.find('\n') + 1;
  while (pos < csv.size()) {
    size_t e = csv.find('\n', pos);
    std::string line = csv.substr(pos, e - pos);
    pos = e + 1;
    ImportRow r;
    std::string err;
    int got = row(c, line.c_str(), &r, &err);
    INFO(line);
    INFO(err);
    REQUIRE(got == 1);   // every row the device exports must import
    rows.push_back(r);
  }
  std::vector<AddStatus> st;
  REQUIRE(s.import_rows(rows, &st));
  s.import_end();
  ImportCount n;
  n.rows = (int)rows.size();
  for (AddStatus x : st) (x == AddStatus::Stored ? n.stored : x == AddStatus::Duplicate ? n.duplicates : n.other)++;
  return n;
}

TEST_CASE("edges: randomized round-trip: export, import elsewhere, export again (1,000 entries)") {
  const uint64_t SEED = 20261209;
  Rng g{SEED};
  for (int round = 0; round < 10; round++) {
    INFO("seed " << SEED << ", round " << round);
    TempDir da("aqhq-rt-a"), db("aqhq-rt-b");
    Store a, b;
    REQUIRE(a.open(da.path.c_str()));
    REQUIRE(b.open(db.path.c_str()));
    int64_t t = 1700000000 + g.below(50000000);
    for (int i = 0; i < 100; i++) {
      t += 1 + g.below(86400);
      const Now now = clock_now(t, 1, (uint32_t)i);
      if (g.below(5) == 0) {
        const char* type = STORE_CARE_TYPES[g.below(STORE_CARE_TYPE_COUNT)];
        float amount = !strcmp(type, "water_change") || g.below(4) == 0 ? (float)g.below(101) : NAN;
        REQUIRE(a.add_care(now, type, amount, nullptr) == AddStatus::Stored);
      } else {
        int m = g.below(M_COUNT);
        float v = random_value(g, metric_spec(m));
        CAPTURE(v);
        REQUIRE(a.add_reading(now, m, v, "manual", "phone", nullptr) == AddStatus::Stored);
      }
    }
    const std::string first = export_csv(a);
    ImportCount same = import_csv(a, first);       // the device's own export
    CHECK(same.rows == 100);
    CHECK(same.duplicates == 100);
    CHECK(same.stored == 0);
    ImportCount moved = import_csv(b, first);      // a fresh device
    CHECK(moved.stored == 100);
    const std::string second = export_csv(b);
    CHECK(essence(second) == essence(first));      // same times, values, units, statuses, order
    CHECK(import_csv(b, second).duplicates == 100);
    CHECK(import_csv(a, second).duplicates == 100);
  }
}

// ---------------- a big import in pieces ----------------
// Past 512 new keys the import's duplicate index folds them into its sorted list; rows from
// before and after the fold must all still be found, within the import and after it.
TEST_CASE("edges: an import of 1,200 rows in pieces stays deduplicated past the index fold") {
  TempDir d("aqhq-edges");
  Store s;
  REQUIRE(s.open(d.path.c_str()));
  auto rows = [](int from, int n) {
    std::vector<ImportRow> v;
    for (int i = from; i < from + n; i++) {
      ImportRow r = {};
      r.type = 'R';
      r.metric = M_NO3;
      r.value = (float)(i % 50);
      r.epoch = 1700000000 + i * 600;
      v.push_back(r);
    }
    return v;
  };
  auto count = [](const std::vector<AddStatus>& st, AddStatus want) {
    int n = 0;
    for (AddStatus a : st) n += a == want;
    return n;
  };
  std::vector<AddStatus> st;
  for (int piece = 0; piece < 3; piece++) {   // 400 each: the fold happens in the second piece
    CAPTURE(piece);
    REQUIRE(s.import_rows(rows(piece * 400, 400), &st));
    CHECK(count(st, AddStatus::Stored) == 400);
  }
  CHECK(s.stats().records == 1200);
  // the same file again, still in the same import: every row is already there
  for (int piece = 0; piece < 3; piece++) {
    CAPTURE(piece);
    REQUIRE(s.import_rows(rows(piece * 400, 400), &st));
    CHECK(count(st, AddStatus::Duplicate) == 400);
  }
  // overlapping pieces, one new row at the end
  REQUIRE(s.import_rows(rows(1000, 201), &st));
  CHECK(count(st, AddStatus::Duplicate) == 200);
  CHECK(st[200] == AddStatus::Stored);
  s.import_end();
  // a later import rebuilds the index from the log
  REQUIRE(s.import_rows(rows(0, 500), &st));
  CHECK(count(st, AddStatus::Duplicate) == 500);
  CHECK(s.stats().records == 1201);
}

// ---------------- damaged log lines (found by fuzzing, tests/fuzz/fuzz_log.cpp) ----------------
static std::string write_segment(const TempDir& d, const std::string& body) {
  {
    Store s;
    REQUIRE(s.open(d.path.c_str()));   // creates log/
  }
  std::string path = d.path + "/log/00000001.log";
  FILE* f = fopen(path.c_str(), "wb");
  REQUIRE(f);
  fwrite(body.data(), 1, body.size(), f);
  fclose(f);
  return path;
}

TEST_CASE("regression: a NUL byte in a log line hid the rest of the segment and shifted new ids") {
  TempDir d("aqhq-edges");
  std::string body = "#aquarium-hq log v1\n"
                     "R,1767000000,1,1,ph,7,manual,phone,\n"
                     "C,1767000100,1,2,water_change,2";
  body += '\0';   // a damaged byte: before the fix, the reader stopped here
  body += "5,c1\n"
          "C,1767000200,1,3,feeding,,\n"
          "R,1767000300,1,4,ph,7.4,manual,phone,\n";
  write_segment(d, body);
  Store s;
  REQUIRE(s.open(d.path.c_str()));
  CHECK(s.stats().records == 3);          // line 2 is skipped, lines 3 and 4 still load
  CHECK(s.stats().skipped_lines == 1);
  std::vector<Entry> v;
  s.recent('C', -1, 10, &v);
  REQUIRE(v.size() == 1);                 // not a water change of "2"
  CHECK((std::string(v[0].event_type) == "feeding" && v[0].id.line == 3));
  EntryId id;
  REQUIRE(s.add_reading(clock_now(1767000400), M_PH, 7.1f, "manual", "phone", nullptr, &id) == AddStatus::Stored);
  CHECK(id.line == 5);                    // was 3: Undo on it would have removed the feeding
  REQUIRE(s.void_entry(clock_now(1767000500), id) == AddStatus::Stored);
  s.recent('C', -1, 10, &v);
  CHECK(v.size() == 1);                   // the feeding is still there
  Store again;
  REQUIRE(again.open(d.path.c_str()));
  CHECK(again.stats().records == 4);
  again.recent('R', M_PH, 10, &v);
  REQUIRE(v.size() == 2);
  CHECK(v[0].value == 7.4f);              // the new one is removed, 7.4 is latest again
}

TEST_CASE("regression: a damaged void pointing ahead hid the next reading saved there") {
  TempDir d("aqhq-edges");
  write_segment(d, "#aquarium-hq log v1\n"
                   "R,1767000000,1,1,ph,7,manual,phone,\n"
                   "V,1767000050,1,2,1.4\n"     // line 2 voids line 4, which doesn't exist yet
                   "R,1767000100,1,3,ph,7.2,manual,phone,\n");
  Store s;
  REQUIRE(s.open(d.path.c_str()));
  CHECK(s.stats().voided == 0);
  CHECK(s.stats().skipped_lines == 1);
  EntryId id;
  REQUIRE(s.add_reading(clock_now(1767000200), M_PH, 7.3f, "manual", "phone", nullptr, &id) == AddStatus::Stored);
  CHECK(id.line == 4);
  CHECK(!s.is_voided(id));
  std::vector<Entry> v;
  Store again;
  REQUIRE(again.open(d.path.c_str()));
  again.recent('R', M_PH, 10, &v);
  REQUIRE(v.size() == 3);
  CHECK(v[0].value == 7.3f);
}

TEST_CASE("regression: log times outside 0..2100 are damage, not dates (overflowed when dating)") {
  TempDir d("aqhq-edges");
  write_segment(d, "#aquarium-hq log v1\n"
                   "R,0,9,100,ph,7,manual,phone,\n"
                   "T,9223372036854775806,9,30\n"             // a damaged clock record
                   "R,-9223372036854775808,9,200,ph,7.1,manual,phone,\n"
                   "R,4102444800,9,300,ph,7.2,manual,phone,\n"
                   "R,4102444799,9,400,ph,7.3,manual,phone,\n");
  Store s;
  REQUIRE(s.open(d.path.c_str()));
  CHECK(s.stats().records == 2);
  CHECK(s.stats().skipped_lines == 3);
  std::vector<Entry> v;
  s.recent('R', M_PH, 10, &v);
  REQUIRE(v.size() == 2);
  CHECK(v[0].epoch == 4102444799);
  CHECK(v[1].epoch == 0);                 // still undated: the damaged clock record didn't date it
  // imports refuse what the loader would skip
  ImportRow r = {};
  r.type = 'R';
  r.metric = M_PH;
  r.value = 7;
  r.epoch = STORE_MAX_EPOCH;
  std::vector<AddStatus> st;
  REQUIRE(s.import_rows({r}, &st));
  CHECK(st[0] == AddStatus::Invalid);
}
