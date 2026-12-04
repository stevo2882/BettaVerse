// Unit tests for api_json.cpp against the shared fixtures in docs/contract/.
// Tiny self-contained harness: each CHECK prints on failure; exit code = failures.
#include "api_json.h"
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

static bool parse(const std::string& json, Snapshot* s, char* err = nullptr) {
  char e[64] = "";
  bool ok = api_parse_summary(json.data(), json.size(), s, e, sizeof e);
  if (err) strcpy(err, e);
  return ok;
}

// Same JSON value, regardless of key order or formatting.
static bool same_json(const char* a, const std::string& b) {
  JsonDocument da, db;
  if (deserializeJson(da, a) || deserializeJson(db, b)) return false;
  return da.as<JsonVariantConst>() == db.as<JsonVariantConst>();
}

static void test_summary_ok() {
  Snapshot s;
  CHECK(parse(read_fixture("summary_ok.json"), &s));
  CHECK(s.storage_ok && s.have_data);
  CHECK(!s.wifi_ok && s.fetched_ms == 0);   // left for the caller
  CHECK(s.m[M_TEMP].age_known && s.water_change_age_known);
  CHECK(s.m[M_TEMP].valid);
  CHECK_NEAR(s.m[M_TEMP].value, 79.2);
  CHECK(!strcmp(s.m[M_TEMP].status, "ok"));
  CHECK(!strcmp(s.m[M_TEMP].source, "sensor"));
  CHECK(s.m[M_TEMP].age_s == 45);
  CHECK_NEAR(s.m[M_PH].value, 7.8);
  CHECK(!strcmp(s.m[M_PH].status, "warning"));
  CHECK(s.m[M_PH].age_s == 7200);
  CHECK(s.m[M_NH3].valid && s.m[M_NH3].value == 0.0f);
  CHECK(s.m[M_NO2].valid);
  CHECK_NEAR(s.m[M_NO3].value, 10.0);
  CHECK(!strcmp(s.m[M_NO3].source, "import"));
  CHECK(s.m[M_NO3].age_s == 93600);
  CHECK(s.water_change_age_s == 259200);   // extra tds_ppm metric is ignored
}

static void test_summary_empty() {
  Snapshot s;
  CHECK(parse(read_fixture("summary_empty.json"), &s));
  CHECK(s.storage_ok && s.have_data);
  for (int i = 0; i < M_COUNT; i++) CHECK(!s.m[i].valid);
  CHECK(s.water_change_age_s == -1);   // null -> none logged
}

static void test_summary_partial_and_integers() {
  // Only some metrics; integer value and missing optional fields.
  const std::string j = R"({"metrics":{"nitrate_ppm":{"value":20,"age_seconds":5}},
                           "last_water_change_age_seconds":0})";
  Snapshot s;
  CHECK(parse(j, &s));
  CHECK(!s.m[M_TEMP].valid);
  CHECK(s.m[M_NO3].valid);
  CHECK_NEAR(s.m[M_NO3].value, 20.0);
  CHECK(!strcmp(s.m[M_NO3].status, "unknown"));
  CHECK(!strcmp(s.m[M_NO3].source, ""));
  CHECK(s.water_change_age_s == 0);
}

static void test_summary_long_strings_truncated() {
  const std::string j = R"({"metrics":{"ph":{"value":7,"status":"a-very-long-status",
                           "source_type":"a-very-long-source","age_seconds":1}}})";
  Snapshot s;
  CHECK(parse(j, &s));
  CHECK(strlen(s.m[M_PH].status) == sizeof(s.m[M_PH].status) - 1);
  CHECK(strlen(s.m[M_PH].source) == sizeof(s.m[M_PH].source) - 1);
}

static void test_summary_errors() {
  Snapshot s;
  char err[64];
  CHECK(!parse("{not json", &s, err));
  CHECK(strlen(err) > 0);
  CHECK(!s.storage_ok && !s.have_data && s.water_change_age_s == -1);
  CHECK(!parse(R"({"detail":"tank 9 not found"})", &s, err));   // a 404 body
  CHECK(!strcmp(err, "no metrics object"));
  CHECK(!parse("", &s, err));
}

static void test_build_reading_matches_fixture() {
  char buf[192];
  size_t n = api_build_reading(buf, sizeof buf, 1, "ph", 6.9f, "guition-jc3248w535-01", "1a2b3c4d-7");
  CHECK(n > 0 && n == strlen(buf));
  CHECK(same_json(buf, read_fixture("reading_post.json")));
  CHECK(strstr(buf, "\"value\":6.9,") != nullptr);   // not 6.900000095 from the float
}

static void test_build_care_matches_fixture() {
  char buf[192];
  size_t n = api_build_care(buf, sizeof buf, 1, "water_change", 25.0f, "1a2b3c4d-8");
  CHECK(n > 0);
  CHECK(same_json(buf, read_fixture("care_post.json")));
}

static void test_build_rounding() {
  char buf[192];
  api_build_reading(buf, sizeof buf, 1, "ammonia_ppm", 0.25f, "d", "r");
  CHECK(strstr(buf, "\"value\":0.25") != nullptr);
  api_build_reading(buf, sizeof buf, 1, "temperature_f", 78.3f, "d", "r");
  CHECK(strstr(buf, "\"value\":78.3") != nullptr);
}

static void test_build_buffer_too_small() {
  char buf[16];
  CHECK(api_build_reading(buf, sizeof buf, 1, "ph", 7.0f, "guition-jc3248w535-01", "x") == 0);
  CHECK(api_build_care(buf, sizeof buf, 1, "water_change", 50.0f, "x") == 0);
}

int main() {
  test_summary_ok();
  test_summary_empty();
  test_summary_partial_and_integers();
  test_summary_long_strings_truncated();
  test_summary_errors();
  test_build_reading_matches_fixture();
  test_build_care_matches_fixture();
  test_build_rounding();
  test_build_buffer_too_small();
  printf("%d checks, %d failed\n", g_checks, g_fail);
  return g_fail ? 1 : 0;
}
