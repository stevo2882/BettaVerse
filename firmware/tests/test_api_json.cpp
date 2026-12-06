// Unit tests for api_json.cpp against the examples in docs/contract/.
// Tiny self-contained harness: each CHECK prints on failure; exit code = failures.
#include "api_json.h"
#include "metrics.h"
#include <ArduinoJson.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <string>

static int g_fail = 0, g_checks = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { g_fail++; \
  printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_NEAR(a, b) CHECK(fabs((double)(a) - (double)(b)) < 1e-4)

static std::string read_fixture(const char* name) {
  std::string path = std::string(CONTRACT_DIR) + "/" + name;
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) { printf("FAIL cannot open %s\n", path.c_str()); g_fail++; return ""; }
  std::string s;
  char buf[512];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
  fclose(f);
  return s;
}

// Same JSON value, regardless of key order or formatting.
static bool same_json(const std::string& a, const std::string& b) {
  JsonDocument da, db;
  if (deserializeJson(da, a) || deserializeJson(db, b)) return false;
  bool same = da.as<JsonVariantConst>() == db.as<JsonVariantConst>();
  if (!same) printf("  got:      %s\n  expected: %s\n", a.c_str(), b.c_str());
  return same;
}

static MetricData metric(float v, const char* source, uint32_t age, bool known = true) {
  MetricData m = {};
  m.valid = true;
  m.value = v;
  snprintf(m.source, sizeof m.source, "%s", source);
  m.age_s = age;
  m.age_known = known;
  return m;
}

static void test_summary() {
  Snapshot s = {};
  s.m[M_TEMP] = metric(79.2f, "sensor", 45);
  s.m[M_PH] = metric(7.8f, "manual", 7200);
  s.m[M_NH3] = metric(0, "manual", 7200);
  s.m[M_NO2] = metric(0, "manual", 0, false);   // saved before a restart, no clock
  s.m[M_NO3] = metric(10, "import", 93600);
  snprintf(s.m[M_PH].status, sizeof s.m[M_PH].status, "ok");   // ignored: recomputed
  s.water_change_age_s = 259200;
  s.water_change_age_known = true;
  s.feeding_age_s = 18000;
  s.feeding_age_known = true;
  s.have_data = s.storage_ok = s.clock_ok = true;
  CHECK(same_json(api_summary_json(s, "Betta tank"), read_fixture("summary_ok.json")));
  CHECK(api_summary_json(s, "Betta tank").find("\"value\":79.2,") != std::string::npos);

  Snapshot e = {};
  e.water_change_age_s = -1;
  e.feeding_age_s = -1;
  e.storage_ok = true;
  CHECK(same_json(api_summary_json(e, "Betta tank"), read_fixture("summary_empty.json")));

  // alert wins; a water change from before a restart is logged but has no age
  s.m[M_NH3] = metric(1.0f, "manual", 10);
  s.water_change_age_known = false;
  JsonDocument d;
  deserializeJson(d, api_summary_json(s, "x"));
  CHECK(!strcmp(d["overall_status"] | "", "alert"));
  CHECK(d["last_water_change_logged"] == true && d["last_water_change_age_seconds"].isNull());
  CHECK(d["last_feeding_logged"] == true && d["last_feeding_age_seconds"] == 18000);
}

static Entry reading(int metric, float v, const char* source_id, int64_t epoch, uint32_t boot, uint32_t up,
                     const char* ref = "") {
  Entry e = {};
  e.type = 'R';
  e.metric = metric;
  e.value = v;
  e.epoch = epoch;
  e.boot = boot;
  e.up_s = up;
  snprintf(e.source_type, sizeof e.source_type, "manual");
  snprintf(e.source_id, sizeof e.source_id, "%s", source_id);
  snprintf(e.client_ref, sizeof e.client_ref, "%s", ref);
  return e;
}

static Entry care(const char* type, float amount, int64_t epoch, uint32_t boot, uint32_t up) {
  Entry e = {};
  e.type = 'C';
  snprintf(e.event_type, sizeof e.event_type, "%s", type);
  e.value = amount;
  e.epoch = epoch;
  e.boot = boot;
  e.up_s = up;
  return e;
}

static EntryId at(uint32_t seg, uint32_t line) { EntryId i; i.seg = seg; i.line = line; return i; }

static void test_trend() {
  Trend t = {};
  t.metric = M_PH;
  t.window_s = 30 * 86400;
  t.n = 3;
  t.p[0] = {1728000, 6.8f};
  t.p[1] = {864000, 7.2f};
  t.p[2] = {7200, 7.6f};
  t.readings = 3;
  t.undated = 1;
  t.min = 6.8f;
  t.max = 7.6f;
  t.latest = 7.6f;
  t.latest_age_s = 7200;
  CHECK(same_json(api_trend_json(t), read_fixture("trend.json")));
  Trend e = {};
  e.metric = M_NO3;
  e.window_s = 7 * 86400;
  CHECK(same_json(api_trend_json(e), read_fixture("trend_empty.json")));
}

static void test_import_csv() {
  CsvColumns c;
  char err[128];
  CHECK(api_csv_columns(api_csv_header(), &c, err, sizeof err));
  std::string csv = read_fixture("export.csv");
  // the export's own rows: two dated ones import, two without a time can't
  std::vector<std::string> lines;
  for (size_t p = csv.find('\n') + 1, e; p < csv.size(); p = e + 1) {
    e = csv.find('\n', p);
    lines.push_back(csv.substr(p, e - p));
  }
  CHECK(lines.size() == 4);
  ImportRow r;
  CHECK(api_csv_import_row(&lines[0][0], c, &r, err, sizeof err) == 1);
  CHECK(r.type == 'R' && r.metric == M_PH && r.epoch == 1733300000 && !strcmp(r.source_id, "phone"));
  CHECK_NEAR(r.value, 7.2f);
  CHECK(api_csv_import_row(&lines[1][0], c, &r, err, sizeof err) == 0);
  CHECK(api_csv_import_row(&lines[2][0], c, &r, err, sizeof err) == 1);
  CHECK(r.type == 'C' && !strcmp(r.event_type, "water_change") && r.epoch == 1733300000);
  CHECK_NEAR(r.value, 25);
  CHECK(api_csv_import_row(&lines[3][0], c, &r, err, sizeof err) == 0);

  // after a spreadsheet: BOM, CRLF, quotes, other column order, a reformatted time,
  // the epoch in scientific notation (so time_utc is used)
  CHECK(api_csv_columns("\xEF\xBB\xBF\"type\",\"time_utc\",\"value\",\"metric_or_event\",\"epoch\",\"unit\"\r", &c, err, sizeof err));
  char l1[] = "\"reading\",\"2024-12-04 08:13:20\",\"7.2\",\"ph\",\"1.7333E+09\",\"pH\"\r";
  CHECK(api_csv_import_row(l1, c, &r, err, sizeof err) == 1);
  CHECK(r.epoch == 1733300000 && r.metric == M_PH && r.source_id[0] == 0);
  char l2[] = "care,2024-12-04T08:13:20Z,\"\",feeding,,";
  CHECK(api_csv_import_row(l2, c, &r, err, sizeof err) == 1);
  CHECK(r.type == 'C' && r.value != r.value);   // no amount
  char l3[] = "\r";
  CHECK(api_csv_import_row(l3, c, &r, err, sizeof err) == 0);
  char l4[] = "reading,2024-12-04T08:13:20Z,26,temperature_f,,°C";
  CHECK(api_csv_import_row(l4, c, &r, err, sizeof err) == -1 && !strcmp(err, "temperature_f must be in °F"));
  char l5[] = "reading,2024-12-04T08:13:20Z,15,ph,,";
  CHECK(api_csv_import_row(l5, c, &r, err, sizeof err) == -1 && !strcmp(err, "ph must be between 0 and 14"));
  char l6[] = "reading,2024-12-04T08:13:20Z,7,tds_ppm,,";
  CHECK(api_csv_import_row(l6, c, &r, err, sizeof err) == -1 && !strcmp(err, "unknown metric 'tds_ppm'"));
  char l7[] = "reading,2024-12-04T08:13:20Z,seven,ph,,";
  CHECK(api_csv_import_row(l7, c, &r, err, sizeof err) == -1);
  char l8[] = "note,2024-12-04T08:13:20Z,7,ph,,";
  CHECK(api_csv_import_row(l8, c, &r, err, sizeof err) == -1);
  char l9[] = "care,2024-12-04T08:13:20Z,,dance,,";
  CHECK(api_csv_import_row(l9, c, &r, err, sizeof err) == -1 && !strcmp(err, "unknown care event 'dance'"));
  char l10[] = "care,2024-12-04T08:13:20Z,150,water_change,,%";
  CHECK(api_csv_import_row(l10, c, &r, err, sizeof err) == -1);
  char l11[] = "reading,2024-13-04T08:13:20Z,7,ph,,";   // month 13: no time
  CHECK(api_csv_import_row(l11, c, &r, err, sizeof err) == 0);
  char l12[] = "reading,2000-02-29 00:00:00,7,ph,,";     // leap day
  CHECK(api_csv_import_row(l12, c, &r, err, sizeof err) == 1 && r.epoch == 951782400);
  CHECK(!api_csv_columns("date,reading,ph", &c, err, sizeof err));

  ImportSummary s = {};
  s.stored = 2;
  s.duplicates = 1;
  s.undated = 2;
  s.rejected = 1;
  s.errors.push_back({7, "ph must be between 0 and 14"});
  CHECK(same_json(api_import_json(s), read_fixture("import_result.json")));
}

static void test_history() {
  Now now = {true, 1733300600, 9, 1000};
  std::vector<Entry> r = {reading(M_PH, 7.2f, "phone", 1733300000, 3, 120, "m3k9x2-7f"),
                          reading(M_NH3, 0.25f, "touchscreen", 0, 7, 45)};
  r[0].id = at(3, 120);
  r[1].id = at(2, 41);
  CHECK(same_json(api_readings_json(r, now), read_fixture("readings_recent.json")));
  std::vector<Entry> c = {care("water_change", 25, 1733300000, 3, 120), care("feeding", NAN, 1733290000, 3, 50)};
  c[0].id = at(3, 118);
  c[1].id = at(3, 97);
  CHECK(same_json(api_care_json(c, now), read_fixture("care_recent.json")));
  CHECK(api_readings_json({}, now) == "{\"readings\":[]}");

  // same boot without a clock: the age comes from uptime
  Now noclock = {false, 0, 7, 105};
  JsonDocument d;
  deserializeJson(d, api_readings_json({r[1]}, noclock));
  CHECK(d["readings"][0]["time"].isNull() && d["readings"][0]["age_seconds"] == 60);
}

static void test_metrics_list() {
  JsonDocument d;
  CHECK(!deserializeJson(d, api_metrics_json()));
  CHECK(d["metrics"].size() == M_COUNT);
  for (int i = 0; i < M_COUNT; i++) {
    CHECK(!strcmp(d["metrics"][i]["key"] | "", metric_spec(i).key));
    CHECK(!strcmp(d["metrics"][i]["label"] | "", metric_spec(i).label));
    CHECK(!strcmp(d["metrics"][i]["unit"] | "", metric_spec(i).unit));
    CHECK(d["metrics"][i]["max"].as<float>() == metric_spec(i).plaus_max);
    CHECK(d["metrics"][i]["warn_max"].as<float>() == metric_spec(i).warn_max);
  }
  CHECK(d["care_types"].size() == (size_t)STORE_CARE_TYPE_COUNT);
  CHECK(!strcmp(d["care_types"][0] | "", "water_change"));
}

static void test_responses() {
  CHECK(same_json(api_saved_json(false), read_fixture("saved.json")));
  CHECK(same_json(api_error_json("ph must be between 0 and 14"), read_fixture("error.json")));
  JsonDocument d;
  deserializeJson(d, api_saved_json(true));
  CHECK(d["duplicate"] == true);
}

static bool parse_reading(const std::string& j, ReadingIn* r, char* err) {
  return api_parse_reading(j.data(), j.size(), r, err, 96);
}
static bool parse_care(const std::string& j, CareIn* c, char* err) {
  return api_parse_care(j.data(), j.size(), c, err, 96);
}

static void test_parse_reading() {
  ReadingIn r;
  char err[96] = "";
  CHECK(parse_reading(read_fixture("reading_post.json"), &r, err));
  CHECK(r.metric == M_PH);
  CHECK_NEAR(r.value, 6.9);
  CHECK(!strcmp(r.source_type, "manual") && !strcmp(r.source_id, "phone"));
  CHECK(!strcmp(r.client_ref, "m3k9x2-7f"));

  // defaults; integers are numbers; unit/status/tank_id from the client are ignored
  CHECK(parse_reading(R"({"metric":"nitrate_ppm","value":20,"unit":"mg/L","status":"ok","tank_id":4})", &r, err));
  CHECK(r.metric == M_NO3 && r.value == 20.0f);
  CHECK(!strcmp(r.source_type, "manual") && !strcmp(r.source_id, "phone") && !r.client_ref[0]);
  CHECK(parse_reading(R"({"metric":"ph","value":7,"client_ref":null})", &r, err) && !r.client_ref[0]);

  CHECK(!parse_reading(R"({"metric":"tds_ppm","value":250})", &r, err));
  CHECK(!strcmp(err, "unknown metric 'tds_ppm'"));
  CHECK(!parse_reading(R"({"value":7})", &r, err));
  CHECK(!parse_reading(R"({"metric":"ph","value":"7"})", &r, err));
  CHECK(!strcmp(err, "value must be a number"));
  CHECK(!parse_reading(R"({"metric":"ph"})", &r, err));
  CHECK(!parse_reading(R"({"metric":7,"value":7})", &r, err));
  CHECK(!parse_reading("[1,2]", &r, err));
  CHECK(!strcmp(err, "expected a JSON object"));
  CHECK(!parse_reading("{oops", &r, err));
  CHECK(strstr(err, "bad JSON") == err);
  CHECK(!parse_reading("", &r, err));
  std::string long_ref(41, 'a');
  CHECK(!parse_reading(R"({"metric":"ph","value":7,"client_ref":")" + long_ref + "\"}", &r, err));
  CHECK(!strcmp(err, "client_ref must be a string of at most 40 characters"));
  CHECK(parse_reading(R"({"metric":"ph","value":7,"client_ref":")" + long_ref.substr(1) + "\"}", &r, err));
}

static void test_parse_care() {
  CareIn c;
  char err[96] = "";
  CHECK(parse_care(read_fixture("care_post.json"), &c, err));
  CHECK(!strcmp(c.event_type, "water_change") && c.amount == 25.0f && !strcmp(c.client_ref, "m3k9x2-80"));
  CHECK(parse_care(R"({"event_type":"feeding"})", &c, err));
  CHECK(c.amount != c.amount && !c.client_ref[0]);   // NaN: no amount
  CHECK(parse_care(R"({"event_type":"feeding","amount_percent":null})", &c, err) && c.amount != c.amount);
  CHECK(!parse_care(R"({"amount_percent":25})", &c, err));
  CHECK(!strcmp(err, "event_type is required"));
  CHECK(!parse_care(R"({"event_type":"water_change","amount_percent":"25"})", &c, err));
  // the type itself is checked by the store (it owns the list)
  CHECK(parse_care(R"({"event_type":"dance"})", &c, err));
}

static void test_parse_void() {
  EntryId id;
  char err[96];
  std::string j = read_fixture("void_post.json");
  CHECK(api_parse_void(j.data(), j.size(), &id, err, sizeof err) && id.seg == 3 && id.line == 120);
  for (const char* bad : {"{}", R"({"id":3.12})", R"({"id":"3"})", R"({"id":"x.1"})", "[]", "nope"}) {
    CHECK(!api_parse_void(bad, strlen(bad), &id, err, sizeof err));
    CHECK(err[0]);
  }
}

static void test_csv() {
  CHECK(read_fixture("export.csv").find(api_csv_header()) == 0);
  std::string csv = api_csv_header();
  char buf[256];
  Entry rows[] = {reading(M_PH, 7.2f, "phone", 1733300000, 3, 120, "m3k9x2-7f"),
                  reading(M_NH3, 0.25f, "touchscreen", 0, 7, 45),
                  care("water_change", 25, 1733300000, 3, 120), care("feeding", NAN, 0, 7, 50)};
  for (const Entry& e : rows) {
    size_t n = api_csv_row(e, buf, sizeof buf);
    CHECK(n > 0 && n == strlen(buf));
    csv += buf;
  }
  CHECK(csv == read_fixture("export.csv"));
  if (csv != read_fixture("export.csv")) printf("%s", csv.c_str());
  CHECK(api_csv_row(rows[0], buf, 20) == 0);
}

int main() {
  test_summary();
  test_parse_void();
  test_history();
  test_trend();
  test_import_csv();
  test_metrics_list();
  test_responses();
  test_parse_reading();
  test_parse_care();
  test_csv();
  printf("%d checks, %d failed\n", g_checks, g_fail);
  return g_fail ? 1 : 0;
}
