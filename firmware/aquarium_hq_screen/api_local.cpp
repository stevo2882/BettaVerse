// The board's data layer behind api.h: readings and care events are stored on the
// microSD card when one is in (SD over SPI, /sdcard/aquarium-hq), else on the board's own
// flash (LittleFS). card.cpp decides at boot and keeps the two in step: a first card gets
// a copy of flash's log; without the card, saving goes on in flash and is handed back to
// the card when it returns. The device password always stays in flash. One task on core 0 does all the slow work: saves from
// the UI queue, Wi-Fi, the clock and the phone web server (net_local.cpp). Aquarium HQ
// works without Wi-Fi: until the clock is set, records are stored with epoch 0 and
// dated once it is.
//
// A temperature probe (DS18B20; its pin is set on the phone page) has its own task on core 0: a conversion
// takes 750 ms, so it never holds up saves or phones. probe.cpp decides what counts and
// when a reading is stored.
//
// The device password (auth.h) lives in the same folder and under the same lock as the
// store: web requests are handled holding it, and Settings' "Remove" is done by the data task.
//
// Threading: the store is shared, so every use holds g_lock; the probe's state is under
// g_probe_lock. The data task never touches LVGL; the UI only calls the api_* functions
// below.
#include "api.h"
#include "auth.h"
#include "kidlock.h"
#include "card.h"
#include "config.h"
#include "local.h"
#include "metrics.h"
#include "probe.h"
#include "settings.h"
#include "store.h"
#include <Arduino.h>
#include <DallasTemperature.h>
#include <OneWire.h>
#include <LittleFS.h>
#include <SD.h>
#include <SPI.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <string.h>
#include <time.h>

static const char* DATA_DIR = "/littlefs";   // LittleFS's mount point in the C file system
static const char* CARD_MOUNT = "/sdcard";
static const char* CARD_DIR = "/sdcard/aquarium-hq";

// The microSD slot's SPI pins (config.example.h). SD_CS -1: don't look for a card.
#ifndef SD_CS
#define SD_CS 10
#endif
#ifndef SD_MOSI
#define SD_MOSI 11
#endif
#ifndef SD_SCK
#define SD_SCK 12
#endif
#ifndef SD_MISO
#define SD_MISO 13
#endif

// Defaults for the settings a phone can change (settings.h)
#ifndef TANK_NAME
#define TANK_NAME "Betta tank"
#endif

#ifndef FISH_NAME
#define FISH_NAME "Bubbles"   // the fish buddy's name (config.example.h)
#endif

#ifndef PROBE_PIN
#define PROBE_PIN -1   // no temperature probe (config.example.h)
#endif

enum JobKind : uint8_t { JOB_READING, JOB_CARE, JOB_UNDO };
struct Job {
  JobKind kind;
  char  name[24];   // metric key or event type
  float value;      // reading value or water-change percent
};

static QueueHandle_t     g_queue;
static SemaphoreHandle_t g_lock;
static Store             g_store;
static uint32_t          g_boot_id;
static volatile uint32_t g_result_seq = 0;
static volatile bool     g_result_ok = false;
static volatile bool     g_forget_wifi = false;   // set by the UI, done by the data task
static volatile bool     g_clear_password = false;   // the same
static Auth              g_auth;                  // under g_lock
static KidLock           g_kid;                   // under g_lock
static volatile bool     g_kid_on = false;        // g_kid.on(), for the UI without the lock
static volatile bool     g_kid_set_due = false, g_kid_clear_due = false;   // from the UI
static char              g_kid_pin[KidLock::PIN_LEN + 1];   // the PIN to set (g_kid_set_due)
static Settings          g_settings;              // under g_lock
static DeviceSettings    g_settings_now = {"", "", -1};   // its values, for the UI and the probe task (g_info_mux)
static StorageWhere      g_where = STORE_FLASH;   // set once at boot
static char              g_card_error[96] = "";
static DeviceInfo        g_info;                  // Settings screen data, refreshed every 2 s
static portMUX_TYPE      g_info_mux = portMUX_INITIALIZER_UNLOCKED;
// Trends: the UI asks (metric, window), the data task reads the log and fills g_trend.
// All under g_info_mux.
static uint32_t          g_trend_req = 0, g_trend_done = 0;
static int               g_trend_metric = 0;
static uint32_t          g_trend_window = 0;
static Trend             g_trend;
static bool              g_trend_ready = false;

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

Store& local_store() { return g_store; }
void   local_lock()   { xSemaphoreTake(g_lock, portMAX_DELAY); }
void   local_unlock() { xSemaphoreGive(g_lock); }
Now    local_now()    { return now(); }
Auth&  local_auth()   { return g_auth; }
KidLock& local_kid()  { return g_kid; }
Settings& local_settings() { return g_settings; }
StorageWhere local_storage_where() { return g_where; }


static const char* status_name(AddStatus s) {
  switch (s) {
    case AddStatus::Stored:    return "stored";
    case AddStatus::Duplicate: return "duplicate (ignored)";
    case AddStatus::Invalid:   return "rejected (invalid)";
    default:                   return "WRITE FAILED";
  }
}

// ---- temperature probe ----
static Probe             g_probe;
static SemaphoreHandle_t g_probe_lock;

// Any task. The lock is only ever held for a few microseconds (never during a conversion
// or a flash write), so waiting for it doesn't stall the UI.
ProbeStatus local_probe() {
  xSemaphoreTake(g_probe_lock, portMAX_DELAY);
  ProbeStatus p = g_probe.status(millis());
  xSemaphoreGive(g_probe_lock);
  return p;
}

static void probe_task(void*) {
  OneWire wire;
  DallasTemperature bus(&wire);
  int pin = -2;   // none looked at yet
  bus.setWaitForConversion(false);   // we wait with vTaskDelay instead, so others run
  DeviceAddress addr;
  bool found = false;
  char id[17] = "";
  for (;;) {
    TickType_t start = xTaskGetTickCount();
    DeviceSettings set;
    api_get_settings(&set);
    if (set.probe_pin != pin) {   // at start, or changed on the phone page: start over on it
      if (pin < 0 && set.probe_pin < 0) Serial.println("[probe] none (choose its pin on the phone page)");
      else if (set.probe_pin < 0) Serial.printf("[probe] GPIO %d no longer used\n", pin);
      else Serial.printf("[probe] looking on GPIO %d\n", set.probe_pin);
      pin = set.probe_pin;
      found = false;
      if (pin >= 0) wire.begin(pin);
      xSemaphoreTake(g_probe_lock, portMAX_DELAY);
      g_probe = Probe();   // not "missing": the old pin's probe is out of the picture
      xSemaphoreGive(g_probe_lock);
    }
    if (pin < 0) {
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    if (!found) {   // at start, and after it stops answering: look again (it may be a new one)
      bus.begin();
      found = bus.getAddress(addr, 0);
      if (found) {
        for (int i = 0; i < 8; i++) snprintf(id + 2 * i, 3, "%02x", addr[i]);
        bus.setResolution(addr, 12);   // 0.0625 C
        Serial.printf("[probe] found %s on GPIO %d\n", id, pin);
      }
    }
    float c = NAN;
    if (found) {
      bus.requestTemperaturesByAddress(addr);
      vTaskDelay(pdMS_TO_TICKS(800));   // a 12-bit conversion takes up to 750 ms
      c = bus.getTempC(addr);           // -127 (DEVICE_DISCONNECTED_C): no answer or a bad CRC
      if (c == DEVICE_DISCONNECTED_C) {
        Serial.printf("[probe] %s not answering\n", id);
        found = false;
      }
    }
    uint32_t t = millis();
    float v = 0;
    xSemaphoreTake(g_probe_lock, portMAX_DELAY);
    g_probe.sample(t, c, id);
    bool due = g_probe.save_due(t, &v);
    xSemaphoreGive(g_probe_lock);
    if (due) {
      local_lock();
      AddStatus st = g_store.add_reading(now(), M_TEMP, v, "sensor", id, nullptr);
      local_unlock();
      Serial.printf("[probe] reading %.1f F: %s\n", v, status_name(st));
      if (st == AddStatus::Stored) {
        xSemaphoreTake(g_probe_lock, portMAX_DELAY);
        g_probe.saved(t, v);
        xSemaphoreGive(g_probe_lock);
      }
    }
    vTaskDelayUntil(&start, pdMS_TO_TICKS(Probe::SAMPLE_MS));
  }
}

static EntryId g_last_saved;   // the screen's last save, for Undo (data task only)

static bool save(const Job& j) {
  if (j.kind == JOB_UNDO) {
    char id[24];
    entry_id_format(g_last_saved, id, sizeof id);
    local_lock();
    AddStatus st = g_last_saved.seg ? g_store.void_entry(now(), g_last_saved) : AddStatus::Invalid;
    local_unlock();
    Serial.printf("[store] undo %s: %s\n", id, status_name(st));
    if (st == AddStatus::Stored || st == AddStatus::Duplicate) { g_last_saved = EntryId(); return true; }
    return false;
  }
  EntryId id;
  local_lock();
  AddStatus st = j.kind == JOB_CARE
      ? g_store.add_care(now(), j.name, j.value, nullptr, &id)
      : g_store.add_reading(now(), metric_from_key(j.name), j.value, "manual", SOURCE_ID, nullptr, &id);
  local_unlock();
  Serial.printf("[store] %s %s=%g: %s\n", j.kind == JOB_CARE ? "care" : "reading", j.name, j.value, status_name(st));
  if (st == AddStatus::Stored) g_last_saved = id;
  return st == AddStatus::Stored || st == AddStatus::Duplicate;
}

// The microSD card, if one is in (FAT32 or exFAT, formatted on a computer).
static bool mount_card() {
  if (SD_CS < 0) return false;
  static SPIClass spi(HSPI);   // SPI3: the display has SPI2 (QSPI)
  spi.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  if (!SD.begin(SD_CS, spi, 20000000, CARD_MOUNT)) {
    Serial.println("[card] no microSD card (or it can't be read)");
    spi.end();
    return false;
  }
  static const char* const TYPES[] = {"none", "MMC", "SD", "SDHC/SDXC", "unknown"};
  int t = SD.cardType();
  Serial.printf("[card] microSD %s, %u MB, %u MB used\n", TYPES[t >= 0 && t <= 4 ? t : 4],
                (unsigned)(SD.totalBytes() >> 20), (unsigned)(SD.usedBytes() >> 20));
  return true;
}

static void mount_storage() {
  // Long reads of a big log (the import check reads all of it) pause 1 tick per segment,
  // so core 0's idle task runs and the 5 s task watchdog doesn't reset the board.
  Store::set_pause([] { vTaskDelay(1); });
  // formatOnFail: the first boot (or a corrupted filesystem) gets a fresh, empty one.
  bool flash = LittleFS.begin(true, DATA_DIR);
  g_settings.begin(DATA_DIR, TANK_NAME, FISH_NAME, PROBE_PIN);   // without flash: the defaults
  g_settings_now = g_settings.get();
  if (!flash) {
    Serial.println("[store] LittleFS mount FAILED (check partitions.csv was flashed)");
    return;
  }
  Serial.printf("[store] LittleFS: %u KB used of %u KB\n", (unsigned)(LittleFS.usedBytes() >> 10),
                (unsigned)(LittleFS.totalBytes() >> 10));
  g_auth.begin(DATA_DIR);   // the device password stays in flash, card or not
  g_kid.begin(DATA_DIR);    // and so does kid mode's PIN
  g_kid_on = g_kid.on();
  Serial.printf("[kid] kid mode %s\n", g_kid.on() ? "on" : "off");
  bool card = mount_card();
  uint32_t t0 = millis();
  CardResult cr = card_prepare(DATA_DIR, card ? CARD_DIR : nullptr, now());
  if (cr.copied) Serial.printf("[card] copied the log from flash onto the card (%u ms)\n", (unsigned)(millis() - t0));
  if (cr.merged || cr.unmerged || cr.voids)
    Serial.printf("[card] from flash, saved while the card was out: %u added, %u removes; %u without a known time stay in flash only\n",
                  (unsigned)cr.merged, (unsigned)cr.voids, (unsigned)cr.unmerged);
  if (cr.error[0]) Serial.printf("[card] %s: saving to flash\n", cr.error);
  if (cr.card_missing) Serial.println("[card] the log is on a microSD card that isn't in: saving to flash until it's back");
  strlcpy(g_card_error, cr.error, sizeof g_card_error);
  g_where = cr.on_card ? STORE_CARD : cr.error[0] ? STORE_CARD_FAILED : cr.card_missing ? STORE_CARD_MISSING : STORE_FLASH;
  const char* dir = cr.on_card ? CARD_DIR : DATA_DIR;
  Serial.printf("[store] log in %s\n", dir);
  if (!g_store.open(dir)) {
    Serial.println("[store] could not open the log folder");
    return;
  }
  Serial.printf("[auth] device password: %s\n", g_auth.is_set() ? "set" : "none (phones can save without one)");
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
  local_lock();
  bool open = g_store.is_open();
  AddStatus st = g_store.note_clock(n);
  local_unlock();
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

// Gathers everything the Settings screen shows. Only here, on core 0: Wi-Fi and the
// filesystem are never touched from the UI core.
static void refresh_info() {
  DeviceInfo d = {};
  net_info(&d);
  Now n = now();
  d.clock_ok = n.valid;
  d.now_epoch = n.epoch;
  d.uptime_s = n.up_s;
  local_lock();
  Store::Stats s = g_store.stats();
  Snapshot snap = {};
  g_store.snapshot(n, &snap);
  d.password_set = g_auth.is_set();
  g_kid_on = g_kid.on();   // a phone may have turned it off
  DeviceSettings set = g_settings.get();   // and changed these
  local_unlock();
  d.storage_ok = snap.storage_ok;
  d.storage_where = g_where;
  strlcpy(d.card_error, g_card_error, sizeof d.card_error);
  d.records = s.records;
  d.log_kb = (s.bytes + 1023) / 1024;
  static uint32_t fs_used = 0, fs_total = 0, fs_at = 0;   // walks the filesystem: every 30 s
  static bool fs_read = false;
  if (!fs_read || millis() - fs_at > 30000) {
    fs_used = (uint32_t)((g_where == STORE_CARD ? SD.usedBytes() : LittleFS.usedBytes()) >> 10);
    fs_total = (uint32_t)((g_where == STORE_CARD ? SD.totalBytes() : LittleFS.totalBytes()) >> 10);
    fs_at = millis();
    fs_read = true;
  }
  d.fs_used_kb = fs_used;
  d.fs_total_kb = fs_total;
  strlcpy(d.build, local_build(), sizeof d.build);
  portENTER_CRITICAL(&g_info_mux);
  g_info = d;
  g_settings_now = set;
  portEXIT_CRITICAL(&g_info_mux);
}

// Reads the log for the Trends screen: a few ms per segment, so only when asked.
static void serve_trend() {
  portENTER_CRITICAL(&g_info_mux);
  uint32_t req = g_trend_req;
  int metric = g_trend_metric;
  uint32_t window = g_trend_window;
  portEXIT_CRITICAL(&g_info_mux);
  if (req == g_trend_done) return;
  static Trend t;   // ~0.8 KB, off the task's stack
  uint32_t t0 = millis();
  local_lock();
  g_store.trend(now(), metric, window, &t);
  local_unlock();
  Serial.printf("[trend] %s %u d: %u readings, %u ms\n", metric_spec(metric).key, (unsigned)(window / 86400),
                (unsigned)t.readings, (unsigned)(millis() - t0));
  t.request = req;   // the UI draws only the answer to its latest request
  portENTER_CRITICAL(&g_info_mux);
  g_trend = t;
  g_trend_ready = true;
  portEXIT_CRITICAL(&g_info_mux);
  g_trend_done = req;
}

static void data_task(void*) {
  bool clock_noted = false;
  uint32_t last_stack_log = 0;
  uint32_t last_info = 0;
  bool info_due = true;
  for (;;) {
    net_loop();   // Wi-Fi, hotspot, mDNS, NTP, web requests from phones
    check_clock(&clock_noted);
    if (g_forget_wifi) {
      g_forget_wifi = false;
      net_forget();
      info_due = true;   // show it straight away
    }
    if (g_clear_password) {
      g_clear_password = false;
      local_lock();
      bool ok = g_auth.clear();
      local_unlock();
      Serial.printf("[auth] device password %s on the screen\n", ok ? "removed" : "NOT removed (flash error)");
      info_due = true;
    }
    if (g_kid_set_due || g_kid_clear_due) {
      bool set = g_kid_set_due;
      g_kid_set_due = false;
      g_kid_clear_due = false;
      uint8_t salt[16];
      esp_fill_random(salt, sizeof salt);
      local_lock();
      bool ok = set ? g_kid.set(g_kid_pin, salt) : g_kid.clear();
      g_kid_on = g_kid.on();
      local_unlock();
      memset(g_kid_pin, 0, sizeof g_kid_pin);
      Serial.printf("[kid] kid mode %s%s\n", set ? "on" : "off", ok ? "" : ": NOT saved (flash error)");
    }
    serve_trend();
    if (millis() - last_stack_log > 60000) {   // with the [sys] status line: margin left
      last_stack_log = millis();
      Serial.printf("[sys] data task: %u bytes of stack never used (of 12288)\n",
                    (unsigned)uxTaskGetStackHighWaterMark(nullptr));
    }
    if (info_due || millis() - last_info > 2000) {
      refresh_info();
      last_info = millis();
      info_due = false;
    }
    Job j;
    if (xQueueReceive(g_queue, &j, pdMS_TO_TICKS(10)) == pdTRUE) {
      g_result_ok = save(j);
      g_result_seq = g_result_seq + 1;
    }
  }
}

void api_begin() {
  g_lock = xSemaphoreCreateMutex();
  g_queue = xQueueCreate(8, sizeof(Job));
  g_boot_id = esp_random();
  g_probe_lock = xSemaphoreCreateMutex();
  mount_storage();
  net_begin();
  // Flash writes, Wi-Fi and HTTP run on core 0, so they never stall LVGL on core 1.
  xTaskCreatePinnedToCore(data_task, "data", 12288, nullptr, 1, nullptr, 0);
  xTaskCreatePinnedToCore(probe_task, "probe", 4096, nullptr, 1, nullptr, 0);
}

// Called by the UI each second. If the data task is busy (a phone downloading the
// CSV, a Wi-Fi scan), the last snapshot is shown rather than freezing the screen.
bool api_get_snapshot(Snapshot* out) {
  static Snapshot last;
  static bool have_last = false;
  if (xSemaphoreTake(g_lock, pdMS_TO_TICKS(30)) == pdTRUE) {
    g_store.snapshot(now(), out);
    xSemaphoreGive(g_lock);
    out->storage_where = g_where;
    probe_apply(local_probe(), out);
    out->fetched_ms = millis();
    last = *out;
    have_last = true;
  } else if (have_last) {
    *out = last;   // its fetched_ms lets the UI keep ages counting
  } else {
    memset(out, 0, sizeof *out);
    out->water_change_age_s = -1;
    out->feeding_age_s = -1;
    out->storage_ok = true;
    out->storage_where = g_where;
    out->fetched_ms = millis();
  }
  net_fill(out);
  return true;
}

static bool enqueue(JobKind kind, const char* name, float v) {
  Job j;
  j.kind = kind;
  strlcpy(j.name, name, sizeof(j.name));
  j.value = v;
  bool ok = xQueueSend(g_queue, &j, 0) == pdTRUE;
  if (!ok) Serial.printf("[store] queue full, dropped %s=%g\n", name, v);
  return ok;
}
bool api_post_reading(const char* metric, float value) { return enqueue(JOB_READING, metric, value); }
bool api_post_care(const char* type, float pct)        { return enqueue(JOB_CARE, type, pct); }
bool api_undo_last()                                   { return enqueue(JOB_UNDO, "undo", 0); }
uint32_t api_result_seq() { return g_result_seq; }
bool api_result_ok()      { return g_result_ok; }

bool api_get_device_info(DeviceInfo* out) {
  portENTER_CRITICAL(&g_info_mux);
  *out = g_info;
  portEXIT_CRITICAL(&g_info_mux);
  return out->build[0] != 0;   // false until the data task has filled it once
}

void api_forget_wifi() { g_forget_wifi = true; }
void api_clear_password() { g_clear_password = true; }

void api_get_settings(DeviceSettings* out) {
  portENTER_CRITICAL(&g_info_mux);
  *out = g_settings_now;
  portEXIT_CRITICAL(&g_info_mux);
}

bool api_kid_mode() { return g_kid_on; }

// Checked here on the UI core (a few ms of hashing), holding the store lock briefly; a busy
// data task (an import, a long trend) makes it KID_BUSY rather than freezing the screen.
static uint32_t g_kid_wait = 0;
KidTry api_kid_try(const char* pin) {
  if (xSemaphoreTake(g_lock, pdMS_TO_TICKS(300)) != pdTRUE) return KID_BUSY;
  uint32_t up = (uint32_t)(esp_timer_get_time() / 1000000);
  KidLock::Result r = g_kid.check(pin, up);
  g_kid_wait = g_kid.wait_s(up);
  xSemaphoreGive(g_lock);
  return r == KidLock::OK || r == KidLock::OFF ? KID_OK : r == KidLock::WAIT ? KID_WAIT : KID_WRONG;
}
uint32_t api_kid_wait_s() { return g_kid_wait; }

void api_kid_set(const char* pin) {
  if (!KidLock::valid(pin)) return;
  strlcpy(g_kid_pin, pin, sizeof g_kid_pin);
  g_kid_on = true;   // the screen locks now; the data task saves it
  g_kid_clear_due = false;   // the last one asked for wins
  g_kid_set_due = true;
}
void api_kid_clear() {
  g_kid_on = false;
  g_kid_set_due = false;
  g_kid_clear_due = true;
}

uint32_t api_request_trend(int metric, uint32_t window_s) {
  portENTER_CRITICAL(&g_info_mux);
  g_trend_metric = metric;
  g_trend_window = window_s;
  uint32_t req = ++g_trend_req;
  portEXIT_CRITICAL(&g_info_mux);
  return req;
}

bool api_get_trend(Trend* out) {
  portENTER_CRITICAL(&g_info_mux);
  bool ready = g_trend_ready;
  if (ready) *out = g_trend;
  portEXIT_CRITICAL(&g_info_mux);
  return ready;
}
