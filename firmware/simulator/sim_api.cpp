// api.h for the desktop simulator, backed by the firmware's real Store (store.cpp,
// metrics.cpp) writing to a folder on the Mac instead of the board's LittleFS.
//
// AQUARIUM_SCENARIO unset: data persists in AQUARIUM_DATA (default build/sim-data), so
//   readings you save survive restarts, as on the board.
// AQUARIUM_SCENARIO = ok | warning | alert | empty | offline | storagefail | noclock:
//   a fresh temporary folder is seeded with that state, so screenshots are repeatable.
//
// Saves "finish" ~0.3 s after the tap, like the board's background task.
#include "api.h"
#include "metrics.h"
#include "store.h"
#include <lvgl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <string>

enum Scenario { S_NONE, S_OK, S_WARNING, S_ALERT, S_EMPTY, S_OFFLINE, S_STORAGEFAIL, S_NOCLOCK };

static Store    g_store;
static Scenario g_scn = S_NONE;
static uint32_t g_boot;
static bool     g_clock = true;
static uint32_t g_seq = 0;
static bool     g_ok = true;
static bool     g_pending = false;
static uint32_t g_pending_since = 0;
static bool     g_pending_care = false;
static char     g_pending_name[24];
static float    g_pending_value = 0;

static Now now() {
  Now n;
  n.valid = g_clock;
  n.epoch = g_clock ? (int64_t)time(nullptr) : 0;
  n.boot = g_boot;
  n.up_s = lv_tick_get() / 1000;
  return n;
}

static Scenario parse_scenario(const char* s) {
  if (!s || !*s) return S_NONE;
  if (!strcmp(s, "ok"))          return S_OK;
  if (!strcmp(s, "warning"))     return S_WARNING;
  if (!strcmp(s, "alert"))       return S_ALERT;
  if (!strcmp(s, "empty"))       return S_EMPTY;
  if (!strcmp(s, "offline"))     return S_OFFLINE;
  if (!strcmp(s, "storagefail")) return S_STORAGEFAIL;
  if (!strcmp(s, "noclock"))     return S_NOCLOCK;
  fprintf(stderr, "Unknown AQUARIUM_SCENARIO '%s', using 'ok'\n", s);
  return S_OK;
}

// A record saved age_s ago (with the clock set), from the given source.
static void seed(int metric, float v, const char* source, uint32_t age_s) {
  Now n = {true, (int64_t)time(nullptr) - age_s, g_boot, 0};
  g_store.add_reading(n, metric, v, source, strcmp(source, "sensor") ? "touchscreen" : "probe1", nullptr);
}
static void seed_water_change(uint32_t age_s) {
  Now n = {true, (int64_t)time(nullptr) - age_s, g_boot, 0};
  g_store.add_care(n, "water_change", 25, nullptr);
}

static void seed_scenario() {
  switch (g_scn) {
    case S_OK:
    case S_OFFLINE:
      seed(M_TEMP, 79.2f, "sensor", 45);
      seed(M_PH, 7.0f, "manual", 2 * 3600);
      seed(M_NH3, 0.0f, "manual", 2 * 3600);
      seed(M_NO2, 0.0f, "manual", 2 * 3600);
      seed(M_NO3, 10.0f, "manual", 2 * 3600);
      seed_water_change(3 * 86400);
      break;
    case S_WARNING:
      seed(M_TEMP, 74.5f, "sensor", 30);
      seed(M_PH, 7.8f, "manual", 5 * 3600);
      seed(M_NH3, 0.25f, "manual", 5 * 3600);
      seed(M_NO2, 0.0f, "manual", 5 * 3600);
      seed(M_NO3, 30.0f, "import", 26 * 3600);
      seed_water_change(9 * 86400);
      break;
    case S_ALERT:
      seed(M_TEMP, 88.1f, "sensor", 12);
      seed(M_PH, 5.6f, "manual", 40 * 60);
      seed(M_NH3, 1.0f, "manual", 40 * 60);
      seed(M_NO2, 0.5f, "manual", 40 * 60);
      seed(M_NO3, 80.0f, "manual", 40 * 60);
      seed_water_change(21 * 86400);
      break;
    case S_NOCLOCK: {
      // saved during an earlier boot while the clock wasn't set; this boot has no clock either
      Now earlier = {false, 0, g_boot ^ 0x5a5a5a5a, 600};
      g_store.add_reading(earlier, M_PH, 7.0f, "manual", "touchscreen", nullptr);
      g_store.add_reading(earlier, M_NO3, 10.0f, "manual", "touchscreen", nullptr);
      g_store.add_care(earlier, "water_change", 25, nullptr);
      g_clock = false;
      break;
    }
    default:
      break;
  }
}

void api_begin() {
  g_scn = parse_scenario(getenv("AQUARIUM_SCENARIO"));
  srand((unsigned)time(nullptr));
  g_boot = (uint32_t)rand();

  std::string dir;
  if (g_scn == S_STORAGEFAIL) {
    dir = "/nonexistent-aquarium-hq/data";   // can't be created: like a flash that won't mount
  } else if (g_scn != S_NONE) {
    char tmpl[] = "/tmp/aquarium-sim-XXXXXX";
    const char* d = mkdtemp(tmpl);
    dir = d ? std::string(d) + "/data" : "";
  } else {
    const char* env = getenv("AQUARIUM_DATA");
    dir = env && *env ? env : "build/sim-data";
  }
  if (g_store.open(dir.c_str())) {
    Store::Stats s = g_store.stats();
    printf("[sim] data in %s: %u records\n", dir.c_str(), (unsigned)s.records);
  } else {
    printf("[sim] could not open data folder %s\n", dir.c_str());
  }
  seed_scenario();
  // As on the board: once the clock is set, record it for this boot.
  if (g_clock) g_store.note_clock(now());
}

// Called from the UI thread each tick, so no locking needed.
static void finish_pending() {
  if (!g_pending || lv_tick_elaps(g_pending_since) < 300) return;
  g_pending = false;
  AddStatus st = g_pending_care
      ? g_store.add_care(now(), g_pending_name, g_pending_value, nullptr)
      : g_store.add_reading(now(), metric_from_key(g_pending_name), g_pending_value, "manual", "touchscreen", nullptr);
  g_ok = st == AddStatus::Stored || st == AddStatus::Duplicate;
  printf("[sim] save %s=%g: %s\n", g_pending_name, g_pending_value, g_ok ? "stored" : "FAILED");
  g_seq++;
}

bool api_get_snapshot(Snapshot* out) {
  finish_pending();
  g_store.snapshot(now(), out);
  out->wifi_ok = g_scn != S_OFFLINE && g_scn != S_STORAGEFAIL;
  out->fetched_ms = lv_tick_get();
  return true;
}

static bool enqueue(bool care, const char* name, float v) {
  if (g_pending) return false;   // one at a time keeps "Busy, try again" reachable
  g_pending = true;
  g_pending_since = lv_tick_get();
  g_pending_care = care;
  snprintf(g_pending_name, sizeof g_pending_name, "%s", name);
  g_pending_value = v;
  return true;
}

bool api_post_reading(const char* metric, float value) { return enqueue(false, metric, value); }
bool api_post_care(const char* type, float pct)        { return enqueue(true, type, pct); }
uint32_t api_result_seq() { finish_pending(); return g_seq; }
bool api_result_ok()      { return g_ok; }
