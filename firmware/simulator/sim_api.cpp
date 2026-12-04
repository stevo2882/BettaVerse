// Fake api.cpp for the desktop simulator. Same interface as the firmware's
// api.h, but data comes from a canned scenario instead of Wi-Fi + HTTP.
//
// AQUARIUM_SCENARIO = ok (default) | warning | alert | empty | noserver | nowifi
//
// Posts behave like the device's queue: they are accepted at once and "finish"
// about 0.8 s later (result_seq bumps). A saved reading or water change updates
// the snapshot, with status computed from a copy of backend/app/thresholds.py.
#include "api.h"
#include <lvgl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* METRIC_KEYS[M_COUNT] = {
    "temperature_f", "ph", "ammonia_ppm", "nitrite_ppm", "nitrate_ppm"};

// ok_min, ok_max, warn_min, warn_max  (mirror of thresholds.py SPECS)
static const float RANGES[M_COUNT][4] = {
    {76, 82, 72, 86},     // temperature_f
    {6.5f, 7.5f, 6.0f, 8.0f},
    {0, 0, 0, 0.25f},
    {0, 0, 0, 0.25f},
    {0, 20, 0, 40},
};

enum Scenario { S_OK, S_WARNING, S_ALERT, S_EMPTY, S_NOSERVER, S_NOWIFI };

static Snapshot g_snap;
static Scenario g_scn = S_OK;
static uint32_t g_seq = 0;
static bool     g_ok = true;
static bool     g_pending = false;
static uint32_t g_pending_since = 0;
static bool     g_pending_care = false;
static int      g_pending_metric = -1;
static float    g_pending_value = 0;

static const char* evaluate(int i, float v) {
  const float* r = RANGES[i];
  if (v >= r[0] && v <= r[1]) return "ok";
  if (v >= r[2] && v <= r[3]) return "warning";
  return "alert";
}

static void set_metric(int i, float v, const char* source, uint32_t age_s) {
  MetricData& m = g_snap.m[i];
  m.valid = true;
  m.value = v;
  snprintf(m.status, sizeof m.status, "%s", evaluate(i, v));
  snprintf(m.source, sizeof m.source, "%s", source);
  m.age_s = age_s;
}

static Scenario parse_scenario(const char* s) {
  if (!s || !*s || !strcmp(s, "ok")) return S_OK;
  if (!strcmp(s, "warning"))  return S_WARNING;
  if (!strcmp(s, "alert"))    return S_ALERT;
  if (!strcmp(s, "empty"))    return S_EMPTY;
  if (!strcmp(s, "noserver")) return S_NOSERVER;
  if (!strcmp(s, "nowifi"))   return S_NOWIFI;
  fprintf(stderr, "Unknown AQUARIUM_SCENARIO '%s', using 'ok'\n", s);
  return S_OK;
}

void api_begin() {
  g_scn = parse_scenario(getenv("AQUARIUM_SCENARIO"));
  memset(&g_snap, 0, sizeof g_snap);
  g_snap.water_change_age_s = -1;
  g_snap.wifi_ok = (g_scn != S_NOWIFI);
  g_snap.server_ok = (g_scn != S_NOWIFI && g_scn != S_NOSERVER);
  g_snap.fetched_ms = lv_tick_get();

  switch (g_scn) {
    case S_OK:
    case S_NOSERVER:   // device keeps the last good values when the server drops
      set_metric(M_TEMP, 79.2f, "sensor", 45);
      set_metric(M_PH,   7.0f,  "manual", 2 * 3600);
      set_metric(M_NH3,  0.0f,  "manual", 2 * 3600);
      set_metric(M_NO2,  0.0f,  "manual", 2 * 3600);
      set_metric(M_NO3,  10.0f, "manual", 2 * 3600);
      g_snap.water_change_age_s = 3 * 86400;
      g_snap.have_data = true;
      break;
    case S_WARNING:
      set_metric(M_TEMP, 74.5f, "sensor", 30);
      set_metric(M_PH,   7.8f,  "manual", 5 * 3600);
      set_metric(M_NH3,  0.25f, "manual", 5 * 3600);
      set_metric(M_NO2,  0.0f,  "manual", 5 * 3600);
      set_metric(M_NO3,  30.0f, "import", 26 * 3600);
      g_snap.water_change_age_s = 9 * 86400;
      g_snap.have_data = true;
      break;
    case S_ALERT:
      set_metric(M_TEMP, 88.1f, "sensor", 12);
      set_metric(M_PH,   5.6f,  "manual", 40 * 60);
      set_metric(M_NH3,  1.0f,  "manual", 40 * 60);
      set_metric(M_NO2,  0.5f,  "manual", 40 * 60);
      set_metric(M_NO3,  80.0f, "manual", 40 * 60);
      g_snap.water_change_age_s = 21 * 86400;
      g_snap.have_data = true;
      break;
    case S_EMPTY:      // server up, nothing logged yet
      g_snap.have_data = true;
      break;
    case S_NOWIFI:     // never connected: no data at all
      break;
  }
}

// Called from the UI thread each tick (via api_result_seq), so no locking needed.
static void finish_pending() {
  if (!g_pending || lv_tick_elaps(g_pending_since) < 800) return;
  g_pending = false;
  g_ok = g_snap.server_ok;
  if (g_ok) {
    // Re-base ages to "now", as a fresh poll would.
    uint32_t extra = lv_tick_elaps(g_snap.fetched_ms) / 1000;
    for (int i = 0; i < M_COUNT; i++)
      if (g_snap.m[i].valid) g_snap.m[i].age_s += extra;
    if (g_snap.water_change_age_s >= 0) g_snap.water_change_age_s += extra;
    g_snap.fetched_ms = lv_tick_get();

    if (g_pending_care) g_snap.water_change_age_s = 0;
    else if (g_pending_metric >= 0) set_metric(g_pending_metric, g_pending_value, "manual", 0);
    g_snap.have_data = true;
  }
  g_seq++;
}

bool api_get_snapshot(Snapshot* out) {
  finish_pending();
  *out = g_snap;
  return true;
}

static bool enqueue(bool care, const char* name, float v) {
  if (g_pending) return false;   // one at a time keeps "Busy, try again" reachable
  if (!g_snap.wifi_ok) {
    // Device queues it and waits for Wi-Fi; in the sim it simply never finishes.
    printf("[sim] queued %s=%g (no Wi-Fi, will not send)\n", name, v);
    return true;
  }
  g_pending = true;
  g_pending_since = lv_tick_get();
  g_pending_care = care;
  g_pending_value = v;
  g_pending_metric = -1;
  if (!care)
    for (int i = 0; i < M_COUNT; i++)
      if (!strcmp(METRIC_KEYS[i], name)) g_pending_metric = i;
  printf("[sim] POST %s %s=%g\n", care ? "/care-events" : "/readings", name, v);
  return true;
}

bool api_post_reading(const char* metric, float value) { return enqueue(false, metric, value); }
bool api_post_care(const char* type, float pct)        { return enqueue(true, type, pct); }
uint32_t api_result_seq() { finish_pending(); return g_seq; }
bool api_result_ok()      { return g_ok; }
