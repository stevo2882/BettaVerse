// Unit tests for web_api.cpp: the phone API routes against a real store in a temp folder.
// The test cases share one store and build on each other's data, so they rely on doctest's
// default order (file order). Run the whole binary, not single cases with -tc.
#include "web_api.h"
#include "api_json.h"
#include "test_support.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <unistd.h>

static Store g_store;
static Settings g_settings;
static std::string g_saved_ssid, g_saved_tz;

// One temp folder for the whole run, opened before the first test case, removed at exit.
static struct SharedStore {
  test::TempDir dir{"aqhq-web"};
  SharedStore() {
    g_store.open(dir.path.c_str());
    g_settings.begin(dir.path.c_str(), "Betta tank", "Bubbles", -1);
  }
} g_shared;

static std::string fake_scan() { return R"({"networks":[{"ssid":"Home","rssi":-50,"secure":true}]})"; }
static bool fake_save(const char* ssid, const char*, const char* tz, char*, size_t) {
  g_saved_ssid = ssid;
  g_saved_tz = tz;
  return true;
}

static WebEnv env(int64_t epoch = 1733300000) {
  WebEnv e = {};
  e.store = &g_store;
  e.now = {true, epoch, 5, 1000};
  e.settings = &g_settings;
  snprintf(e.net.hostname, sizeof e.net.hostname, "aquarium");
  snprintf(e.net.hotspot_ip, sizeof e.net.hotspot_ip, "192.168.4.1");
  snprintf(e.net.timezone, sizeof e.net.timezone, "UTC0");
  e.scan_json = fake_scan;
  e.save_wifi = fake_save;
  return e;
}

static WebResponse call(const char* method, const char* path, const std::string& body = "", WebEnv e = env()) {
  WebRequest r;
  r.method = method;
  std::string p = path;
  size_t q = p.find('?');
  r.path = p.substr(0, q);
  if (q != std::string::npos) r.query = p.substr(q + 1);
  r.body = body;
  WebResponse res;
  web_handle(r, e, &res);
  return res;
}

static JsonDocument parse(const WebResponse& r) {
  JsonDocument d;
  if (deserializeJson(d, r.body)) printf("  not JSON: %s\n", r.body.c_str());
  return d;
}

TEST_CASE("web: pages") {
  WebResponse r = call("GET", "/");
  CHECK((r.status == 200 && strstr(r.type, "text/html") && r.body.find("Log a reading") != std::string::npos));
  r = call("GET", "/setup");
  CHECK((r.status == 200 && r.body.find("Wi-Fi setup") != std::string::npos));
  CHECK(call("POST", "/").status == 405);
  CHECK(call("GET", "/nope").status == 404);
  CHECK(call("GET", "/api/nope").status == 404);
  CHECK(call("DELETE", "/api/readings").status == 405);
}

TEST_CASE("web: captive portal") {
  WebEnv e = env();
  e.net.hotspot = true;   // hotspot on, not on the home network: everything leads to setup
  WebResponse r = call("GET", "/", "", e);
  CHECK(r.body.find("Wi-Fi setup") != std::string::npos);
  r = call("GET", "/hotspot-detect.html", "", e);
  CHECK((r.status == 302 && r.location == "http://192.168.4.1/setup"));
  r = call("GET", "/generate_204", "", e);
  CHECK(r.status == 302);
  CHECK(call("GET", "/api/nope", "", e).status == 404);   // the API is never redirected
  CHECK(call("GET", "/api/summary", "", e).status == 200);
  e.net.connected = true;   // both: the normal page again
  CHECK(call("GET", "/", "", e).body.find("Log a reading") != std::string::npos);
  CHECK(call("GET", "/generate_204", "", e).status == 404);
}

TEST_CASE("web: save and read") {
  JsonDocument d = parse(call("GET", "/api/summary"));
  CHECK((!strcmp(d["overall_status"] | "", "unknown") && d["metrics"].size() == 0));

  WebResponse r = call("POST", "/api/readings", R"({"metric":"ph","value":7.9,"client_ref":"abc-1"})");
  CHECK(r.status == 201);
  CHECK(parse(r)["duplicate"] == false);
  r = call("POST", "/api/readings", R"({"metric":"ph","value":7.9,"client_ref":"abc-1"})");   // a retry
  CHECK((r.status == 200 && parse(r)["duplicate"] == true));
  CHECK(g_store.stats().records == 1);
  // the same ref from another source is a different save
  CHECK(call("POST", "/api/readings", R"({"metric":"ph","value":7.0,"source_id":"script","client_ref":"abc-1"})").status == 201);
  CHECK(call("POST", "/api/readings", R"({"metric":"nitrate_ppm","value":10})").status == 201);

  d = parse(call("GET", "/api/summary", "", env(1733300060)));
  CHECK(!strcmp(d["metrics"]["ph"]["status"] | "", "ok"));        // 7.0, the latest
  CHECK(!strcmp(d["metrics"]["ph"]["unit"] | "", "pH"));
  CHECK(d["metrics"]["ph"]["age_seconds"] == 60);
  CHECK((d["clock_set"] == true && d["storage_ok"] == true));

  d = parse(call("GET", "/api/readings?metric=ph"));
  CHECK(d["readings"].size() == 2);
  CHECK(!strcmp(d["readings"][0]["source_id"] | "", "script"));
  CHECK(!strcmp(d["readings"][1]["status"] | "", "warning"));
  CHECK(parse(call("GET", "/api/readings?limit=1"))["readings"].size() == 1);
  CHECK(parse(call("GET", "/api/readings"))["readings"].size() == 3);
  CHECK(call("GET", "/api/readings?metric=tds_ppm").status == 400);

  CHECK(call("POST", "/api/care-events", R"({"event_type":"water_change","amount_percent":30,"client_ref":"c1"})").status == 201);
  CHECK(call("POST", "/api/care-events", R"({"event_type":"water_change","amount_percent":30,"client_ref":"c1"})").status == 200);
  CHECK(call("POST", "/api/care-events", R"({"event_type":"feeding"})").status == 201);
  d = parse(call("GET", "/api/care-events?limit=5"));
  CHECK((d["care_events"].size() == 2 && !strcmp(d["care_events"][0]["event_type"] | "", "feeding")));
  d = parse(call("GET", "/api/trend?metric=ph&days=7", "", env(1733300060)));
  CHECK((d["readings"] == 2 && d["points"].size() == 2 && d["days"] == 7));
  CHECK((d["points"][0]["value"] == 7.9f && d["points"][1]["age_seconds"] == 60));
  CHECK(!strcmp(d["latest"]["status"] | "", "ok"));
  d = parse(call("GET", "/api/trend?metric=nitrate_ppm"));   // days defaults to 30
  CHECK((d["days"] == 30 && d["readings"] == 1));
  CHECK(parse(call("GET", "/api/trend?metric=ammonia_ppm"))["latest"].isNull());
  CHECK(call("GET", "/api/trend").status == 400);
  CHECK(call("GET", "/api/trend?metric=tds_ppm").status == 400);
  CHECK(call("GET", "/api/trend?metric=ph&days=0").status == 400);
  CHECK(call("GET", "/api/trend?metric=ph&days=400").status == 400);
  CHECK(call("POST", "/api/trend").status == 405);

  d = parse(call("GET", "/api/summary"));
  CHECK((d["last_water_change_logged"] == true && d["last_water_change_age_seconds"] == 0));
  CHECK((d["last_feeding_logged"] == true && d["last_feeding_age_seconds"] == 0));
}

TEST_CASE("web: bad input") {
  uint32_t before = g_store.stats().records;
  WebResponse r = call("POST", "/api/readings", R"({"metric":"ph","value":15})");
  CHECK((r.status == 400 && !strcmp(parse(r)["error"] | "", "ph must be between 0 and 14")));
  r = call("POST", "/api/readings", R"({"metric":"ph","value":7,"source_type":"guess"})");
  CHECK(r.status == 400);
  r = call("POST", "/api/readings", R"({"metric":"ph","value":7,"client_ref":"has space"})");
  CHECK(r.status == 400);
  CHECK(call("POST", "/api/readings", "not json").status == 400);
  CHECK(call("POST", "/api/care-events", R"({"event_type":"dance"})").status == 400);
  CHECK(call("POST", "/api/care-events", R"({"event_type":"water_change","amount_percent":150})").status == 400);
  CHECK(g_store.stats().records == before);
}

TEST_CASE("web: status and metrics") {
  JsonDocument d = parse(call("GET", "/api/status"));
  CHECK((d["wifi"]["connected"] == false && d["wifi"]["ip"].isNull()));
  CHECK((!strcmp(d["hostname"] | "", "aquarium") && !strcmp(d["timezone"] | "", "UTC0")));
  CHECK((d["clock_set"] == true && d["time"] == 1733300000));
  CHECK((d["storage"]["ok"] == true && d["storage"]["records"] == g_store.stats().records));
  CHECK(d["wifi_setup"] == true);
  CHECK(d["wifi"]["problem"].isNull());
  WebEnv e = env();
  snprintf(e.net.problem, sizeof e.net.problem, "wrong password?");
  d = parse(call("GET", "/api/status", "", e));
  CHECK(!strcmp(d["wifi"]["problem"] | "", "wrong password?"));
  d = parse(call("GET", "/api/metrics"));
  CHECK((d["metrics"].size() == M_COUNT && d["care_types"].size() == 7));
}

TEST_CASE("web: wifi setup") {
  JsonDocument d = parse(call("GET", "/api/wifi/scan"));
  CHECK(!strcmp(d["networks"][0]["ssid"] | "", "Home"));
  WebResponse r = call("POST", "/api/wifi", R"({"ssid":"Home","password":"secret123","timezone":"EST5EDT,M3.2.0,M11.1.0"})");
  CHECK((r.status == 200 && g_saved_ssid == "Home" && g_saved_tz == "EST5EDT,M3.2.0,M11.1.0"));
  CHECK(call("POST", "/api/wifi", R"({"ssid":"Open","password":""})").status == 200);   // open network
  CHECK(call("POST", "/api/wifi", R"({"ssid":"","password":"secret123"})").status == 400);
  CHECK(call("POST", "/api/wifi", R"({"ssid":"Home","password":"short"})").status == 400);
  CHECK(call("POST", "/api/wifi", R"({"ssid":"Home","password":"secret123","timezone":"Bad Zone"})").status == 400);
  CHECK(call("POST", "/api/wifi", R"({"ssid":"Home","password":"secret123","timezone":"<+0530>-5:30"})").status == 200);
  WebEnv e = env();
  e.scan_json = nullptr;
  e.save_wifi = nullptr;
  CHECK(call("GET", "/api/wifi/scan", "", e).status == 404);
  CHECK(call("POST", "/api/wifi", R"({"ssid":"Home"})", e).status == 404);
}

TEST_CASE("web: csv") {
  WebResponse r = call("GET", "/api/export.csv");
  CHECK((r.status == 200 && r.stream_csv && r.attachment == "aquarium-hq.csv"));
  std::string csv;
  web_stream_csv(g_store, [](void* ctx, const char* d, size_t n) { ((std::string*)ctx)->append(d, n); }, &csv);
  CHECK(csv.find("time_utc,epoch,type,") == 0);
  CHECK(csv.find(",reading,ph,7.9,pH,warning,manual,phone,abc-1,5,1000\n") != std::string::npos);
  CHECK(csv.find(",care,water_change,30,%,,,,c1,5,1000\n") != std::string::npos);
  int lines = 0;
  for (char c : csv) lines += c == '\n';
  CHECK(lines == 1 + (int)g_store.stats().records);
}

TEST_CASE("web: import") {
  std::string csv;
  web_stream_csv(g_store, [](void* ctx, const char* d, size_t n) { ((std::string*)ctx)->append(d, n); }, &csv);
  uint32_t before = g_store.stats().records;
  // round trip: this device's own export is all duplicates
  WebResponse r = call("POST", "/api/import?done=1", csv);
  JsonDocument d = parse(r);
  CHECK((r.status == 200 && d["ok"] == true && d["stored"] == 0));
  CHECK((d["duplicates"] == (int)before && d["undated"] == 0 && d["rejected"] == 0));
  CHECK(g_store.stats().records == before);

  std::string body = std::string(api_csv_header()) +
      "2024-12-01T00:00:00Z,1733011200,reading,ph,6.9,pH,ok,manual,phone,x,1,1\n"
      "\r\n"
      ",,reading,ph,7.0,pH,ok,manual,phone,,2,5\n"
      "2024-12-01T00:00:00Z,1733011200,reading,ph,15,pH,,manual,phone,,1,1\n"
      "2024-12-01T00:00:00Z,1733011200,care,feeding,,,,,,,1,1\n";
  d = parse(call("POST", "/api/import?line=10", body));
  CHECK((d["stored"] == 2 && d["undated"] == 1 && d["rejected"] == 1 && d["duplicates"] == 0));
  CHECK((d["errors"].size() == 1 && d["errors"][0]["line"] == 13));   // blank lines count
  CHECK(!strcmp(d["errors"][0]["error"] | "", "ph must be between 0 and 14"));
  CHECK(g_store.stats().records == before + 2);
  d = parse(call("POST", "/api/import", body));   // again: nothing new
  CHECK((d["stored"] == 0 && d["duplicates"] == 2));
  d = parse(call("GET", "/api/readings?metric=ph&limit=200"));
  bool found = false;
  for (JsonObject o : d["readings"].as<JsonArray>())
    if (o["value"] == 6.9f) found = !strcmp(o["source_type"] | "", "import");
  CHECK(found);

  CHECK(call("POST", "/api/import", "date,what,how much\n1,2,3\n").status == 400);
  std::string big = api_csv_header();
  for (int i = 0; i < 501; i++) big += "2024-12-01T00:00:00Z,1733011200,care,feeding,,,,,,,1,1\n";
  CHECK(call("POST", "/api/import", big).status == 400);
  CHECK(call("GET", "/api/import").status == 405);
}

TEST_CASE("web: query") {
  CHECK(web_query_value("metric=ph&limit=20", "limit") == "20");
  CHECK(web_query_value("metric=ph&limit=20", "metric") == "ph");
  CHECK(web_query_value("xmetric=1&metric=nitrate_ppm", "metric") == "nitrate_ppm");
  CHECK(web_query_value("a=b%20c+d%2", "a") == "b c d%2");
  CHECK((web_query_value("", "a").empty() && web_query_value("a", "a").empty()));
}

TEST_CASE("web: void") {
  WebEnv later = env(1733400000);
  CHECK(call("POST", "/api/readings", R"({"metric":"ph","value":6.1})", later).status == 201);
  JsonDocument d = parse(call("GET", "/api/readings?metric=ph&limit=1", "", later));
  std::string id = d["readings"][0]["id"] | "";
  CHECK((d["readings"][0]["value"] == 6.1f && !id.empty()));
  CHECK(parse(call("GET", "/api/summary", "", later))["metrics"]["ph"]["value"] == 6.1f);
  std::string body = "{\"id\":\"" + id + "\"}";
  WebResponse r = call("POST", "/api/void", body, later);
  CHECK((r.status == 201 && parse(r)["duplicate"] == false));
  r = call("POST", "/api/void", body, later);                       // a retry
  CHECK((r.status == 200 && parse(r)["duplicate"] == true));
  d = parse(call("GET", "/api/readings?metric=ph&limit=1", "", later));
  CHECK(strcmp(d["readings"][0]["id"] | "", id.c_str()) != 0);       // gone from the history
  CHECK((parse(call("GET", "/api/summary", "", later))["metrics"]["ph"]["value"] != 6.1f));   // JSON proxies can't be decomposed: compare as one bool
  CHECK(call("POST", "/api/void", R"({"id":"1.99999"})", later).status == 404);
  CHECK(call("POST", "/api/void", R"({"id":"99.1"})", later).status == 404);
  CHECK(call("POST", "/api/void", R"({"id":"x"})", later).status == 400);
  CHECK(call("POST", "/api/void", "{}", later).status == 400);
  CHECK(call("GET", "/api/void", "", later).status == 405);
  // care events have ids too
  d = parse(call("GET", "/api/care-events?limit=1", "", later));
  CHECK(strchr(d["care_events"][0]["id"] | "", '.') != nullptr);
}


// ---------------- every route, setup mode, Wi-Fi edges ----------------
TEST_CASE("web: page aliases and HEAD") {
  WebResponse r = call("GET", "/index.html");
  CHECK((r.status == 200 && r.body.find("Log a reading") != std::string::npos));
  CHECK(!strcmp(r.type, "text/html; charset=utf-8"));
  // HEAD is answered like GET (the server sends the headers only)
  for (const char* p : {"/", "/index.html", "/setup", "/api/summary", "/api/metrics", "/api/status", "/api/readings",
                        "/api/care-events", "/api/trend?metric=ph", "/api/export.csv"}) {
    CAPTURE(p);
    WebResponse get = call("GET", p), head = call("HEAD", p);
    CHECK(head.status == get.status);
    CHECK(std::string(head.type) == get.type);
  }
  CHECK(call("HEAD", "/api/void").status == 405);
}

TEST_CASE("web: on the setup hotspot every API route still answers") {
  WebEnv e = env();
  e.net.hotspot = true;   // not on the home network yet
  snprintf(e.net.hotspot_ssid, sizeof e.net.hotspot_ssid, "AquariumHQ");
  for (const char* p : {"/index.html", "/setup"}) {
    CAPTURE(p);
    WebResponse r = call("GET", p, "", e);
    CHECK((r.status == 200 && r.body.find("Wi-Fi setup") != std::string::npos));
  }
  for (const char* p : {"/api/summary", "/api/metrics", "/api/status", "/api/readings", "/api/care-events",
                        "/api/trend?metric=ph", "/api/export.csv", "/api/wifi/scan"}) {
    CAPTURE(p);
    CHECK(call("GET", p, "", e).status == 200);
  }
  CHECK(call("HEAD", "/connecttest.txt", "", e).status == 302);   // a phone's portal check, by HEAD
  CHECK(call("POST", "/connecttest.txt", "", e).status == 404);   // only GET / HEAD are sent to setup
  // saving still works from the hotspot (a phone on it can log a reading)
  CHECK(call("POST", "/api/readings", R"({"metric":"ph","value":7.0,"client_ref":"hotspot-1"})", e).status == 201);
  JsonDocument d = parse(call("GET", "/api/status", "", e));
  CHECK((d["wifi"]["hotspot"] == true && !strcmp(d["wifi"]["hotspot_ssid"] | "", "AquariumHQ")));
  CHECK(!strcmp(d["wifi"]["hotspot_ip"] | "", "192.168.4.1"));
  CHECK((d["wifi"]["connected"] == false && d["wifi"]["ip"].isNull() && d["wifi"]["rssi"].isNull()));
}

TEST_CASE("web: status on the home network") {
  WebEnv e = env();
  e.net.connected = true;
  snprintf(e.net.ssid, sizeof e.net.ssid, "Home");
  snprintf(e.net.ip, sizeof e.net.ip, "192.168.1.50");
  e.net.rssi = -61;
  JsonDocument d = parse(call("GET", "/api/status", "", e));
  CHECK((d["wifi"]["connected"] == true && !strcmp(d["wifi"]["ssid"] | "", "Home")));
  CHECK((!strcmp(d["wifi"]["ip"] | "", "192.168.1.50") && d["wifi"]["rssi"] == -61));
  e.now.valid = false;   // clock not set yet
  d = parse(call("GET", "/api/status", "", e));
  CHECK((d["clock_set"] == false && d["time"].isNull() && d["uptime_s"] == 1000));
}

static bool failing_save(const char*, const char*, const char*, char* err, size_t n) {
  snprintf(err, n, "flash full");
  return false;
}
static bool silent_failing_save(const char*, const char*, const char*, char*, size_t) { return false; }

TEST_CASE("web: wifi save limits and failures") {
  auto post = [](const std::string& body, WebEnv e = env()) { return call("POST", "/api/wifi", body, e); };
  const std::string s32(32, 's'), p63(63, 'p'), tz63 = "EST5EDT," + std::string(55, 'M');
  CHECK(post(R"({"ssid":")" + s32 + R"(","password":""})").status == 200);
  CHECK(post(R"({"ssid":")" + s32 + R"(s","password":""})").status == 400);   // 33
  CHECK(post(R"({"ssid":"Home","password":")" + p63 + R"("})").status == 200);
  CHECK(post(R"({"ssid":"Home","password":")" + p63 + R"(p"})").status == 400);   // 64
  CHECK(post(R"({"ssid":"Home","password":"1234567"})").status == 400);           // 7
  CHECK(post(R"({"ssid":"Home","password":"12345678"})").status == 200);          // 8
  CHECK(post(R"({"ssid":"Home","password":"","timezone":")" + tz63 + R"("})").status == 200);
  CHECK(post(R"({"ssid":"Home","password":"","timezone":")" + tz63 + R"(M"})").status == 400);   // 64
  CHECK(post(R"({"ssid":"Home","password":"","timezone":"UT"})").status == 400);  // too short
  CHECK(post(R"({"ssid":"Home","password":"","timezone":"UTC0;rm"})").status == 400);
  WebResponse r = post(R"(["Home","secret123"])");
  CHECK(r.status == 400);
  CHECK(parse(r)["error"] == "expected a JSON object");
  CHECK(post("{\"ssid\":").status == 400);

  WebEnv e = env();
  e.save_wifi = failing_save;
  r = post(R"({"ssid":"Home","password":"secret123"})", e);
  CHECK((r.status == 500 && parse(r)["error"] == "flash full"));
  e.save_wifi = silent_failing_save;
  r = post(R"({"ssid":"Home","password":"secret123"})", e);
  CHECK((r.status == 500 && parse(r)["error"] == "could not save"));
}

TEST_CASE("web: query edge cases") {
  CHECK(web_query_value("a=&b=2", "a").empty());
  CHECK(web_query_value("a=1&a=2", "a") == "1");            // the first one counts
  CHECK(web_query_value("a=%zz%4", "a") == "%zz%4");        // bad escapes stay as they are
  CHECK(web_query_value("a=%41%62", "a") == "Ab");
  CHECK(web_query_value("ab=1", "a").empty());               // a longer key doesn't match
  CHECK(web_query_value("&&a=1&", "a") == "1");
  // what the routes make of odd values
  CHECK(call("GET", "/api/readings?limit=abc").status == 200);   // not a number: 1..200 clamp
  CHECK(call("GET", "/api/readings?metric=").status == 200);     // empty: all metrics
  CHECK(call("GET", "/api/trend?metric=ph&days=7days").status == 200);
  CHECK(call("GET", "/api/trend?metric=ph&days=-1").status == 400);
  CHECK(call("GET", "/api/trend?metric=p%68").status == 200);    // %68 = h
}

// Writes fail as on a full or broken flash: nothing written (Store::set_write_fn).
static size_t no_write(const void*, size_t, FILE*) { return 0; }

TEST_CASE("web: a failing flash is a 503 on every save, and nothing is stored") {
  JsonDocument before = parse(call("GET", "/api/readings?limit=1"));
  const std::string id = before["readings"][0]["id"].as<std::string>();
  REQUIRE(!id.empty());
  const uint32_t records = g_store.stats().records;

  Store::set_write_fn(no_write);
  WebResponse r = call("POST", "/api/readings", R"({"metric":"ph","value":7.1,"client_ref":"flash-1"})");
  CHECK((r.status == 503 && parse(r)["error"] == "storage error: not saved"));
  r = call("POST", "/api/care-events", R"({"event_type":"feeding","client_ref":"flash-2"})");
  CHECK((r.status == 503 && parse(r)["error"] == "storage error: not saved"));
  r = call("POST", "/api/void", "{\"id\":\"" + id + "\"}");
  CHECK((r.status == 503 && parse(r)["error"] == "storage error: not removed"));
  r = call("POST", "/api/import", "type,metric_or_event,value,epoch\nreading,ph,7.3,1733000000\n");
  CHECK((r.status == 503 && parse(r)["error"] == "storage error: this piece wasn't saved"));
  Store::set_write_fn(nullptr);

  CHECK(g_store.stats().records == records);
  CHECK(parse(call("GET", "/api/readings?limit=1"))["readings"][0]["id"] == id);   // not removed
  // the flash works again: the same saves now go through (their refs weren't remembered)
  CHECK(call("POST", "/api/readings", R"({"metric":"ph","value":7.1,"client_ref":"flash-1"})").status == 201);
  CHECK(call("POST", "/api/import", "type,metric_or_event,value,epoch\nreading,ph,7.3,1733000000\n").status == 200);
  CHECK(g_store.stats().records == records + 2);
}

TEST_CASE("web: the summary shows a working probe's live temperature, and a missing one") {
  WebEnv e = env();
  CHECK(parse(call("GET", "/api/summary", "", e))["probe"] == "none");
  e.probe = {PROBE_OK, 85.0f, 2, "28ff641e8016034c"};
  JsonDocument d = parse(call("GET", "/api/summary", "", e));
  CHECK(d["probe"] == "ok");
  CHECK(d["metrics"]["temperature_f"]["value"] == 85.0f);
  CHECK(d["metrics"]["temperature_f"]["source_type"] == "sensor");
  CHECK(d["metrics"]["temperature_f"]["status"] == "warning");
  CHECK(d["metrics"]["temperature_f"]["age_seconds"] == 2);
  CHECK((d["overall_status"] != "unknown"));
  e.probe.state = PROBE_MISSING;
  d = parse(call("GET", "/api/summary", "", e));
  CHECK(d["probe"] == "missing");
  CHECK((d["metrics"]["temperature_f"]["value"] != 85.0f));   // what's stored, not the last live value
}

// ---- the device password (auth.h) ----

static void fake_random(uint8_t* out, size_t n) {
  for (size_t i = 0; i < n; i++) out[i] = (uint8_t)(i * 31 + 7);
}

static WebResponse call_as(const char* method, const char* path, const std::string& body, WebEnv e,
                           const std::string& auth) {
  WebRequest r;
  r.method = method;
  std::string p = path;
  size_t q = p.find('?');
  r.path = p.substr(0, q);
  if (q != std::string::npos) r.query = p.substr(q + 1);
  r.body = body;
  r.auth = auth;
  WebResponse res;
  web_handle(r, e, &res);
  return res;
}

TEST_CASE("web: with no password set, saves need no login, and login says so") {
  test::TempDir dir("aqhq-web-auth");
  Auth auth;
  auth.begin(dir.path.c_str());
  WebEnv e = env();
  e.auth = &auth;
  e.random_bytes = fake_random;
  CHECK(parse(call("GET", "/api/status", "", e))["password_set"] == false);
  CHECK(call("POST", "/api/readings", R"({"metric":"ph","value":7.0,"client_ref":"auth-open-1"})", e).status == 201);
  WebResponse r = call("POST", "/api/login", R"({"password":"fishfood42"})", e);
  CHECK((r.status == 400 && parse(r)["error"] == "no device password is set"));
  // a server without password support (e.auth null): everything open, no password route
  CHECK(call("POST", "/api/password", R"({"password":"fishfood42"})").status == 404);
  CHECK(call("POST", "/api/login", R"({"password":"fishfood42"})").status == 400);
}

TEST_CASE("web: a device password protects saves and settings, not viewing") {
  test::TempDir dir("aqhq-web-auth");
  Auth auth;
  auth.begin(dir.path.c_str());
  WebEnv e = env();
  e.auth = &auth;
  e.random_bytes = fake_random;

  // set it (no password yet: no login needed)
  WebResponse r = call("POST", "/api/password", R"({"password":"fishfood42"})", e);
  REQUIRE(r.status == 200);
  std::string token = parse(r)["token"].as<std::string>();
  CHECK(token.size() == 64);
  // the reply has the shape of docs/contract/login.json
  JsonDocument example;
  REQUIRE_FALSE(deserializeJson(example, test::read_file(std::string(CONTRACT_DIR) + "/login.json")));
  JsonDocument got = parse(r);
  CHECK(got.as<JsonObject>().size() == example.as<JsonObject>().size());
  for (JsonPair kv : example.as<JsonObject>()) {
    CHECK_MESSAGE(got[kv.key()].is<JsonVariant>(), kv.key().c_str());
    CHECK((got[kv.key()].is<bool>() == kv.value().is<bool>() &&
           got[kv.key()].is<const char*>() == kv.value().is<const char*>()));
  }
  CHECK(example["token"].as<std::string>().size() == 64);
  CHECK(parse(call("GET", "/api/status", "", e))["password_set"] == true);

  // every save and setting now needs it
  struct { const char* path; const char* body; } writes[] = {
      {"/api/readings", R"({"metric":"ph","value":7.1,"client_ref":"auth-1"})"},
      {"/api/care-events", R"({"event_type":"feeding","client_ref":"auth-2"})"},
      {"/api/void", R"({"id":"1.1"})"},
      {"/api/import", "type,metric_or_event,value,epoch\n"},
      {"/api/wifi", R"({"ssid":"Home","password":"","timezone":""})"},
      {"/api/password", R"({"password":""})"},
  };
  for (auto& w : writes) {
    r = call("POST", w.path, w.body, e);
    CHECK_MESSAGE(r.status == 401, w.path);
    CHECK(parse(r)["error"] == "password needed: log in first");
    CHECK_MESSAGE(call_as("POST", w.path, w.body, e, "Bearer nope").status == 401, w.path);
    CHECK_MESSAGE(call_as("POST", w.path, w.body, e, token).status == 401, w.path);   // "Bearer " is needed
  }
  CHECK(auth.is_set());   // the unauthorized removal above did nothing
  // viewing stays open
  for (const char* p : {"/", "/setup", "/api/summary", "/api/metrics", "/api/status", "/api/readings",
                        "/api/trend?metric=ph", "/api/care-events", "/api/export.csv", "/api/wifi/scan"})
    CHECK_MESSAGE(call("GET", p, "", e).status == 200, p);

  // with the token, saves work
  std::string bearer = "Bearer " + token;
  CHECK(call_as("POST", "/api/readings", writes[0].body, e, bearer).status == 201);
  CHECK(call_as("POST", "/api/care-events", writes[1].body, e, bearer).status == 201);
  CHECK(call_as("POST", "/api/wifi", writes[4].body, e, bearer).status == 200);

  // log in from another phone
  r = call("POST", "/api/login", R"({"password":"fishfood42"})", e);
  CHECK((r.status == 200 && parse(r)["ok"] == true && parse(r)["token"] == token));
  r = call("POST", "/api/login", R"({"password":"fishfood43"})", e);
  CHECK((r.status == 401 && parse(r)["error"] == "wrong password"));
  CHECK(call("POST", "/api/login", R"({"pass":"fishfood42"})", e).status == 400);
  CHECK(call("POST", "/api/login", R"({"password":42})", e).status == 400);
  CHECK(call("POST", "/api/login", "not json", e).status == 400);
  CHECK(call("GET", "/api/login", "", e).status == 405);
  CHECK(call("GET", "/api/password", "", e).status == 405);

  // change it: the reply's token works, the old one doesn't
  CHECK(call_as("POST", "/api/password", R"({"password":"short"})", e, bearer).status == 400);
  CHECK(call_as("POST", "/api/password", R"({"nope":1})", e, bearer).status == 400);
  r = call_as("POST", "/api/password", R"({"password":"bloodworms7"})", e, bearer);
  REQUIRE(r.status == 200);
  std::string bearer2 = "Bearer " + parse(r)["token"].as<std::string>();
  CHECK(bearer2 != bearer);
  CHECK(call_as("POST", "/api/readings", R"({"metric":"ph","value":7.2,"client_ref":"auth-3"})", e, bearer).status == 401);
  CHECK(call_as("POST", "/api/readings", R"({"metric":"ph","value":7.2,"client_ref":"auth-3"})", e, bearer2).status == 201);

  // remove it: open again
  r = call_as("POST", "/api/password", R"({"password":""})", e, bearer2);
  CHECK((r.status == 200 && parse(r)["token"] == ""));
  CHECK(parse(call("GET", "/api/status", "", e))["password_set"] == false);
  CHECK(call("POST", "/api/readings", R"({"metric":"ph","value":7.3,"client_ref":"auth-4"})", e).status == 201);
}

TEST_CASE("web: too many wrong passwords lock logging in, with the wait in the reply") {
  test::TempDir dir("aqhq-web-auth");
  Auth auth;
  auth.begin(dir.path.c_str());
  uint8_t salt[16] = {};
  REQUIRE(auth.set("fishfood42", salt));
  WebEnv e = env();
  e.auth = &auth;
  e.random_bytes = fake_random;
  e.now.up_s = 1000;
  for (int i = 0; i < 5; i++) CHECK(call("POST", "/api/login", R"({"password":"guess-guess"})", e).status == 401);
  e.now.up_s = 1015;
  WebResponse r = call("POST", "/api/login", R"({"password":"fishfood42"})", e);
  CHECK(r.status == 429);
  CHECK(parse(r)["error"] == "too many wrong passwords: try again in 45 s");
  e.now.up_s = 1060;
  CHECK(call("POST", "/api/login", R"({"password":"fishfood42"})", e).status == 200);
}

TEST_CASE("web: a password that can't be saved is a 503, and nothing changes") {
  Auth auth;
  auth.begin("/nonexistent-aqhq-dir/data");
  WebEnv e = env();
  e.auth = &auth;
  e.random_bytes = fake_random;
  WebResponse r = call("POST", "/api/password", R"({"password":"fishfood42"})", e);
  CHECK((r.status == 503 && parse(r)["error"] == "storage error: password not saved"));
  CHECK_FALSE(auth.is_set());
}

// ---- firmware updates over Wi-Fi (fw_update.h) ----

static size_t g_fw_bytes = 0;
static int g_fw_commits = 0;
static bool fw_begin(size_t, char*, size_t) { g_fw_bytes = 0; return true; }
static bool fw_write(const uint8_t*, size_t n, char*, size_t) { g_fw_bytes += n; return true; }
static bool fw_finish(bool commit, char*, size_t) { g_fw_commits += commit; return true; }
static const UpdateSink FW_SINK = {fw_begin, fw_write, fw_finish};

static std::string fw_image(bool marker = true, uint8_t chip = 9) {
  std::string v(20000, 'x');
  v[0] = (char)0xE9;
  v[12] = (char)chip;
  v[13] = 0;
  if (marker) v.replace(9000, strlen(FwUpdate::MARKER), FwUpdate::MARKER);
  v[FwUpdate::HASH_FLAG_OFFSET] = 1;   // digest appended: the last 32 bytes, 00 01 02 ...
  for (int i = 0; i < 32; i++) v[v.size() - 32 + i] = (char)i;
  return v;
}

TEST_CASE("web: firmware updates: status, a good file, refused files") {
  // a server without updates (env() leaves update null)
  JsonDocument st = parse(call("GET", "/api/status"));
  CHECK(st["updates"] == false);
  CHECK(st["firmware"].isNull());
  CHECK(call("POST", "/api/update", fw_image()).status == 404);
  CHECK(call("GET", "/api/update").status == 405);

  WebEnv e = env();
  e.update = &FW_SINK;
  e.firmware = "Dec 10 2026 14:03:11";
  st = parse(call("GET", "/api/status", "", e));
  CHECK(st["updates"] == true);
  CHECK(st["firmware"] == "Dec 10 2026 14:03:11");
  CHECK(st["firmware_id"].isNull());
  e.firmware_id = "";   // the board couldn't read its image's digest
  CHECK(parse(call("GET", "/api/status", "", e))["firmware_id"].isNull());
  e.firmware_id = "1a12a7ceb2ff4765";
  st = parse(call("GET", "/api/status", "", e));
  CHECK(st["firmware_id"] == "1a12a7ceb2ff4765");

  g_fw_commits = 0;
  WebResponse r = call("POST", "/api/update", fw_image(), e);
  CHECK(r.status == 200);
  CHECK(r.body == R"({"ok":true,"restarting":true,"firmware_id":"0001020304050607"})");
  JsonDocument example;
  REQUIRE_FALSE(deserializeJson(example, test::read_file(std::string(CONTRACT_DIR) + "/update.json")));
  CHECK(parse(r) == example);
  CHECK(g_fw_bytes == 20000);
  CHECK(g_fw_commits == 1);
  std::string plain = fw_image();
  plain[FwUpdate::HASH_FLAG_OFFSET] = 0;   // no SHA-256 appended: installed, but no id
  r = call("POST", "/api/update", plain, e);
  CHECK(r.body == R"({"ok":true,"restarting":true,"firmware_id":null})");
  g_fw_commits = 1;

  r = call("POST", "/api/update", fw_image(false), e);
  CHECK((r.status == 400 && parse(r)["error"] == "not Aquarium HQ firmware (aquarium_hq_screen.ino.bin is needed)"));
  r = call("POST", "/api/update", fw_image(true, 0), e);
  CHECK((r.status == 400 && parse(r)["error"] == "firmware for another chip: this board is an ESP32-S3"));
  r = call("POST", "/api/update", "", e);
  CHECK((r.status == 400 && parse(r)["error"] == "not an Aquarium HQ firmware file: the size is wrong (at most 3 MB)"));
  CHECK(g_fw_commits == 1);
}

TEST_CASE("web: a firmware update needs the device password when one is set") {
  test::TempDir dir("aqhq-web-auth");
  Auth auth;
  auth.begin(dir.path.c_str());
  uint8_t salt[16] = {};
  REQUIRE(auth.set("fishfood42", salt));
  WebEnv e = env();
  e.auth = &auth;
  e.update = &FW_SINK;
  g_fw_commits = 0;
  WebResponse r = call("POST", "/api/update", fw_image(), e);
  CHECK((r.status == 401 && parse(r)["error"] == "password needed: log in first"));
  CHECK(call_as("POST", "/api/update", fw_image(), e, "Bearer nope").status == 401);
  CHECK(g_fw_commits == 0);
  CHECK(call_as("POST", "/api/update", fw_image(), e, "Bearer " + auth.token()).status == 200);
  CHECK(g_fw_commits == 1);

  // the board's streaming path asks the same question before the first byte
  WebRequest req;
  req.method = "POST";
  req.path = "/api/update";
  WebResponse res;
  CHECK_FALSE(web_update_allowed(req, e, &res));
  CHECK(res.status == 401);
  req.auth = "Bearer " + auth.token();
  CHECK(web_update_allowed(req, e, &res));
  req.method = "PUT";
  CHECK_FALSE(web_update_allowed(req, e, &res));
  CHECK(res.status == 405);
}

TEST_CASE("web: status says where the log is kept: flash, the card, or flash because of the card") {
  struct { StorageWhere w; const char* where; const char* card; } cases[] = {
      {STORE_FLASH, "flash", "none"},
      {STORE_CARD, "card", "ok"},
      {STORE_CARD_MISSING, "flash", "missing"},
      {STORE_CARD_FAILED, "flash", "failed"},
      {(StorageWhere)9, "flash", "none"},   // out of range: as if no card
  };
  for (const auto& c : cases) {
    WebEnv e = env();
    e.storage_where = c.w;
    JsonDocument d = parse(call("GET", "/api/status", "", e));
    CAPTURE((int)c.w);
    CHECK(!strcmp(d["storage"]["where"] | "", c.where));
    CHECK(!strcmp(d["storage"]["card"] | "", c.card));
  }
}

// curl -d sends application/x-www-form-urlencoded. The board's WebServer turns such a body
// into form fields and passes no body on, so the routes saw an empty one ("bad JSON", or
// login's 400) while the simulator read it fine. Refused the same way everywhere now.
TEST_CASE("regression: a JSON body sent form-encoded (curl -d) wasn't refused clearly") {
  for (const char* path : {"/api/readings", "/api/care-events", "/api/void", "/api/import", "/api/wifi",
                           "/api/login", "/api/password", "/api/kid-mode", "/api/settings"}) {
    CAPTURE(path);
    WebRequest r;
    r.method = "POST";
    r.path = path;
    r.body = R"({"metric":"ph","value":7.0})";
    r.type = "application/x-www-form-urlencoded";
    WebResponse res;
    WebEnv e = env();
    web_handle(r, e, &res);
    CHECK(res.status == 415);
    CHECK(std::string(parse(res)["error"] | "").find("Content-Type: application/json") != std::string::npos);
    r.type = "Application/X-WWW-Form-Urlencoded; charset=utf-8";   // any case, with parameters
    web_handle(r, e, &res);
    CHECK(res.status == 415);
  }
  // JSON and CSV types (and none, as from fetch with a string body) still reach the routes.
  WebRequest r;
  r.method = "POST";
  r.path = "/api/readings";
  r.body = R"({"metric":"ph","value":7.0})";
  for (const char* type : {"application/json", "text/plain;charset=UTF-8", ""}) {
    CAPTURE(type);
    r.type = type;
    WebResponse res;
    WebEnv e = env();
    web_handle(r, e, &res);
    CHECK(res.status == 201);
  }
}

TEST_CASE("web: kid mode is shown in the status and turned off from the phone") {
  test::TempDir dir("aqhq-web-kid");
  KidLock kid;
  kid.begin(dir.path.c_str());
  WebEnv e = env();
  e.kid = &kid;
  CHECK(parse(call("GET", "/api/status", "", e))["kid_mode"] == false);
  static const uint8_t salt[16] = {7};
  REQUIRE(kid.set("1234", salt));   // turned on on the screen
  CHECK(parse(call("GET", "/api/status", "", e))["kid_mode"] == true);

  CHECK(call("POST", "/api/kid-mode", "nope", e).status == 400);
  CHECK(call("POST", "/api/kid-mode", R"({"on":"no"})", e).status == 400);
  WebResponse r = call("POST", "/api/kid-mode", R"({"on":true})", e);
  CHECK((r.status == 400 && std::string(parse(r)["error"] | "").find("on the screen") != std::string::npos));
  CHECK(kid.on());
  CHECK(call("GET", "/api/kid-mode", "", e).status == 405);

  r = call("POST", "/api/kid-mode", R"({"on":false})", e);
  CHECK(r.status == 200);
  CHECK(parse(r)["ok"] == true);
  CHECK(parse(r)["kid_mode"] == false);
  CHECK_FALSE(kid.on());
  CHECK(parse(call("GET", "/api/status", "", e))["kid_mode"] == false);
  CHECK(call("POST", "/api/kid-mode", R"({"on":false})", e).status == 200);   // already off: fine

  // a server without kid mode
  CHECK(call("POST", "/api/kid-mode", R"({"on":false})").status == 404);
  CHECK(parse(call("GET", "/api/status"))["kid_mode"] == false);
}

TEST_CASE("web: turning kid mode off needs the device password when one is set") {
  test::TempDir dir("aqhq-web-kid-auth");
  KidLock kid;
  kid.begin(dir.path.c_str());
  Auth auth;
  auth.begin(dir.path.c_str());
  static const uint8_t salt[16] = {3};
  REQUIRE(kid.set("4321", salt));
  REQUIRE(auth.set("fishfood42", salt));
  WebEnv e = env();
  e.kid = &kid;
  e.auth = &auth;
  CHECK(call("POST", "/api/kid-mode", R"({"on":false})", e).status == 401);
  CHECK(kid.on());
  CHECK(call_as("POST", "/api/kid-mode", R"({"on":false})", e, "Bearer " + auth.token()).status == 200);
  CHECK_FALSE(kid.on());
}

TEST_CASE("web: the names and the probe's pin") {
  test::TempDir dir("aqhq-web-settings");
  Settings set;
  set.begin(dir.path.c_str(), "Betta tank", "Bubbles", -1);
  WebEnv e = env();
  e.settings = &set;
  JsonDocument d = parse(call("GET", "/api/settings", "", e));
  CHECK(d["tank_name"] == "Betta tank");
  CHECK(d["fish_name"] == "Bubbles");
  CHECK(d["probe_pin"].isNull());

  WebResponse r = call("POST", "/api/settings", R"({"tank_name":"Finn's tank","fish_name":"Finn","probe_pin":17})", e);
  CHECK(r.status == 200);
  JsonDocument want;
  REQUIRE_FALSE(deserializeJson(want, test::read_file(CONTRACT_DIR "/settings.json")));
  CHECK((parse(r) == want));
  CHECK((parse(call("GET", "/api/settings", "", e)) == want));
  CHECK(parse(call("GET", "/api/summary", "", e))["tank_name"] == "Finn's tank");

  // one at a time: the others stay; null: no probe
  CHECK(call("POST", "/api/settings", R"({"probe_pin":null})", e).status == 200);
  CHECK(set.get().probe_pin == -1);
  CHECK(std::string(set.get().fish_name) == "Finn");
  CHECK(call("DELETE", "/api/settings", "", e).status == 405);
}

TEST_CASE("web: settings that aren't accepted change nothing") {
  test::TempDir dir("aqhq-web-settings-bad");
  Settings set;
  set.begin(dir.path.c_str(), "Betta tank", "Bubbles", 2);   // a pin only this build's config.h allows
  WebEnv e = env();
  e.settings = &set;
  for (const char* body : {"nope", "[]", "{}", R"({"color":"red"})", R"({"tank_name":""})", R"({"tank_name":null})",
                           R"({"tank_name":7})", R"({"tank_name":"1234567890123456789012345"})",
                           R"({"fish_name":"12345678901234567"})", R"({"fish_name":"Ren\u00e9"})",
                           R"({"fish_name":"a\u0000b"})", R"({"probe_pin":19})", R"({"probe_pin":-1})",
                           R"({"probe_pin":"17"})", R"({"probe_pin":17.5})",
                           R"({"fish_name":"Good","probe_pin":0})"}) {
    CAPTURE(body);
    CHECK(call("POST", "/api/settings", body, e).status == 400);
  }
  CHECK(std::string(set.get().fish_name) == "Bubbles");
  CHECK(set.get().probe_pin == 2);
  JsonDocument d = parse(call("GET", "/api/settings", "", e));
  CHECK(d["probe_pins"][d["probe_pins"].size() - 1] == 2);   // offered too, so saving the form keeps it
  CHECK(call("POST", "/api/settings", R"({"probe_pin":2})", e).status == 200);

  Settings none;   // no storage
  none.begin("/nonexistent-aqhq", "Betta tank", "Bubbles", -1);
  e.settings = &none;
  CHECK(call("POST", "/api/settings", R"({"fish_name":"Finn"})", e).status == 503);
}

TEST_CASE("web: settings need the device password when one is set; reading them doesn't") {
  test::TempDir dir("aqhq-web-settings-auth");
  Settings set;
  set.begin(dir.path.c_str(), "Betta tank", "Bubbles", -1);
  Auth auth;
  auth.begin(dir.path.c_str());
  static const uint8_t salt[16] = {3};
  REQUIRE(auth.set("fishfood42", salt));
  WebEnv e = env();
  e.settings = &set;
  e.auth = &auth;
  CHECK(call("GET", "/api/settings", "", e).status == 200);
  CHECK(call("POST", "/api/settings", R"({"fish_name":"Finn"})", e).status == 401);
  CHECK(std::string(set.get().fish_name) == "Bubbles");
  CHECK(call_as("POST", "/api/settings", R"({"fish_name":"Finn"})", e, "Bearer " + auth.token()).status == 200);
}

TEST_CASE("web: the phone page's name fields take as much as the device does") {
  std::string html = call("GET", "/").body;
  CHECK(html.find("id=\"stank\" maxlength=\"" + std::to_string(TANK_NAME_MAX) + "\"") != std::string::npos);
  CHECK(html.find("id=\"sfish\" maxlength=\"" + std::to_string(FISH_NAME_MAX) + "\"") != std::string::npos);
}
