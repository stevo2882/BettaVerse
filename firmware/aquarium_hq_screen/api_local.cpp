// The board's data layer behind api.h: readings and care events are stored on the
// board's own flash (LittleFS) by a background task, and Wi-Fi is kept connected for
// the clock (NTP) and phone access (phase 4). Aquarium HQ works without Wi-Fi: until
// the clock is set, records are stored with epoch 0 and dated once it is.
//
// Threading: the store is shared, so every use holds g_lock. The data task runs on
// core 0 and never touches LVGL; the UI only calls the api_* functions below.
#include "api.h"
#include "config.h"
#include "metrics.h"
#include "store.h"
#include <Arduino.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <time.h>

static const char* DATA_DIR = "/littlefs";   // LittleFS's mount point in the C file system

// Older config.h files (made before the clock existed) don't define these.
#ifndef TIMEZONE
#define TIMEZONE "UTC0"
#endif
#ifndef NTP_SERVER
#define NTP_SERVER "pool.ntp.org"
#endif

struct Job {
  bool  is_care;
  char  name[24];   // metric key or event type
  float value;      // reading value or water-change percent
};

static QueueHandle_t     g_queue;
static SemaphoreHandle_t g_lock;
static Store             g_store;
static uint32_t          g_boot_id;
static volatile bool     g_wifi_ok = false;
static volatile uint32_t g_result_seq = 0;
static volatile bool     g_result_ok = false;

// The clock counts as set once NTP has moved it past 2024. (It also survives a
// software restart, so after a crash it can be valid straight away.)
static Now now() {
  Now n;
  time_t t = time(nullptr);
  n.valid = t > 1704067200;
  n.epoch = n.valid ? (int64_t)t : 0;
  n.boot = g_boot_id;
  n.up_s = (uint32_t)(esp_timer_get_time() / 1000000);   // doesn't wrap like millis()
  return n;
}

static const char* status_name(AddStatus s) {
  switch (s) {
    case AddStatus::Stored:    return "stored";
    case AddStatus::Duplicate: return "duplicate (ignored)";
    case AddStatus::Invalid:   return "rejected (invalid)";
    default:                   return "WRITE FAILED";
  }
}

static const char* wifi_reason(wl_status_t st) {
  switch (st) {
    case WL_NO_SSID_AVAIL:   return "SSID not found (2.4 GHz only)";
    case WL_CONNECT_FAILED:  return "connect failed (password?)";
    case WL_CONNECTION_LOST: return "connection lost";
    default:                 return "not connected";
  }
}

static bool save(const Job& j) {
  xSemaphoreTake(g_lock, portMAX_DELAY);
  AddStatus st = j.is_care
      ? g_store.add_care(now(), j.name, j.value, nullptr)
      : g_store.add_reading(now(), metric_from_key(j.name), j.value, "manual", SOURCE_ID, nullptr);
  xSemaphoreGive(g_lock);
  Serial.printf("[store] %s %s=%g: %s\n", j.is_care ? "care" : "reading", j.name, j.value, status_name(st));
  return st == AddStatus::Stored || st == AddStatus::Duplicate;
}

static void mount_storage() {
  // formatOnFail: the first boot (or a corrupted filesystem) gets a fresh, empty one.
  if (!LittleFS.begin(true, DATA_DIR)) {
    Serial.println("[store] LittleFS mount FAILED (check partitions.csv was flashed)");
    return;
  }
  Serial.printf("[store] LittleFS: %u KB used of %u KB\n", (unsigned)(LittleFS.usedBytes() >> 10),
                (unsigned)(LittleFS.totalBytes() >> 10));
  if (!g_store.open(DATA_DIR)) {
    Serial.println("[store] could not open the log folder");
    return;
  }
  Store::Stats s = g_store.stats();
  Serial.printf("[store] loaded %u records from %u segments (%u KB)", (unsigned)s.records,
                (unsigned)s.segments, (unsigned)(s.bytes >> 10));
  if (s.skipped_lines || s.skipped_segments)
    Serial.printf(", skipped %u lines and %u segments", (unsigned)s.skipped_lines, (unsigned)s.skipped_segments);
  Serial.println();
}

// Once per boot, when the clock first reads true: tell the store, so this boot's
// clockless records get real times.
static void check_clock(bool* noted) {
  static uint32_t next_try_ms = 0;
  if (*noted || (int32_t)(millis() - next_try_ms) < 0) return;
  Now n = now();
  if (!n.valid) return;
  xSemaphoreTake(g_lock, portMAX_DELAY);
  bool open = g_store.is_open();
  AddStatus st = g_store.note_clock(n);
  xSemaphoreGive(g_lock);
  // A failed write is retried a minute later; a store that never opened can't take it.
  *noted = st != AddStatus::IoError || !open;
  if (!*noted) next_try_ms = millis() + 60000;
  time_t t = (time_t)n.epoch;
  struct tm lt;
  localtime_r(&t, &lt);
  char buf[32];
  strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S %Z", &lt);
  Serial.printf("[clock] set: %s, %u s after boot; clock record %s\n", buf, (unsigned)n.up_s, status_name(st));
}

static void data_task(void*) {
  uint32_t last_wifi_try = 0;
  bool was_connected = false;
  bool sntp_started = false;
  bool clock_noted = false;
  for (;;) {
    // Wi-Fi: optional. Kept up for the clock and phones; saves never wait for it.
    wl_status_t st = WiFi.status();
    bool connected = st == WL_CONNECTED;
    if (connected && !was_connected)
      Serial.printf("[wifi] connected: IP %s, RSSI %d dBm\n", WiFi.localIP().toString().c_str(), (int)WiFi.RSSI());
    if (connected && !sntp_started) {
      // SNTP keeps itself going from here (re-syncs about hourly, survives reconnects).
      configTzTime(TIMEZONE, NTP_SERVER, "time.google.com");
      sntp_started = true;
      Serial.printf("[clock] asking %s for the time\n", NTP_SERVER);
    }
    if (!connected && was_connected) Serial.println("[wifi] disconnected");
    was_connected = connected;
    g_wifi_ok = connected;
    if (!connected && millis() - last_wifi_try > 30000) {
      last_wifi_try = millis();
      Serial.printf("[wifi] %s, retrying '%s'\n", wifi_reason(st), WIFI_SSID);
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASS);
    }

    check_clock(&clock_noted);

    Job j;
    if (xQueueReceive(g_queue, &j, pdMS_TO_TICKS(500)) == pdTRUE) {
      g_result_ok = save(j);
      g_result_seq = g_result_seq + 1;
    }
  }
}

void api_begin() {
  g_lock = xSemaphoreCreateMutex();
  g_queue = xQueueCreate(8, sizeof(Job));
  g_boot_id = esp_random();
  setenv("TZ", TIMEZONE, 1);   // for local times on screen; NTP's configTzTime sets it again
  tzset();
  mount_storage();
  Serial.printf("[wifi] joining '%s' (optional)\n", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  // Flash writes and Wi-Fi run on core 0, so they never stall LVGL on core 1.
  xTaskCreatePinnedToCore(data_task, "data", 8192, nullptr, 1, nullptr, 0);
}

bool api_get_snapshot(Snapshot* out) {
  xSemaphoreTake(g_lock, portMAX_DELAY);
  g_store.snapshot(now(), out);
  xSemaphoreGive(g_lock);
  out->wifi_ok = g_wifi_ok;
  out->fetched_ms = millis();
  return true;
}

static bool enqueue(bool care, const char* name, float v) {
  Job j;
  j.is_care = care;
  strlcpy(j.name, name, sizeof(j.name));
  j.value = v;
  bool ok = xQueueSend(g_queue, &j, 0) == pdTRUE;
  if (!ok) Serial.printf("[store] queue full, dropped %s=%g\n", name, v);
  return ok;
}
bool api_post_reading(const char* metric, float value) { return enqueue(false, metric, value); }
bool api_post_care(const char* type, float pct)        { return enqueue(true, type, pct); }
uint32_t api_result_seq() { return g_result_seq; }
bool api_result_ok()      { return g_result_ok; }
